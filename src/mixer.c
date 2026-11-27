/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
#include "mixer.h"
#include "surround.h"
#include "stream.h"
#include "fxchain.h"
#include "midiq.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MAX_BLOCK    1024
#define SMOOTH_COEF  0.0005f
#define SNAP_THRESH  0.0005f
#define PEAK_DECAY   0.92f

/* Used only by the audio thread. */
static float s_mixL[MAX_BLOCK], s_mixR[MAX_BLOCK];
static float s_rg[MAX_BLOCK], s_pl[MAX_BLOCK], s_pr[MAX_BLOCK];
static float s_blk[MAX_BLOCK * 2];
static float s_chpeak[MAX_CHANNELS];
static float s_chpk_l[MAX_CHANNELS], s_chpk_r[MAX_CHANNELS];   /* stereo: after volume + pan */
#define PAN_COMP 1.0f              /* step 36: centre pan is now 0 dB -> the meter shows exactly the output */
static float s_cl[MAX_BLOCK], s_cr[MAX_BLOCK];          /* channel sum (only with a non-standard route) */
static float s_hw[MAX_HW_OUT][MAX_BLOCK];               /* card outputs (direct and from the master) */
static RouteMask s_hw_used;                              /* which s_hw are already cleared in this block */
static float s_fxl[MAX_BLOCK], s_fxr[MAX_BLOCK];        /* channel with plugins: the sum before the plugins and the volume */

/* Adds the signal to a target: 0 = Master L, 1 = Master R, 2+k = output k+1 of the card */
static void route_add(int dest, const float *src, unsigned n)
{
    float *d;
    if (dest == 0)      d = s_mixL;
    else if (dest == 1) d = s_mixR;
    else {
        int k = dest - 2;
        if (k >= MAX_HW_OUT) return;
        if (!(s_hw_used & RBIT(k))) { memset(s_hw[k], 0, n * sizeof(float)); s_hw_used |= RBIT(k); }
        d = s_hw[k];
    }
    for (unsigned i = 0; i < n; ++i) d[i] += src[i];
}

/* 1.4.19: the buffer of a sound card output (cleared the first time in this block) */
static float *hw_buf(int k, unsigned n)
{
    if (k < 0 || k >= MAX_HW_OUT) return NULL;
    if (!(s_hw_used & RBIT(k))) { memset(s_hw[k], 0, n * sizeof(float)); s_hw_used |= RBIT(k); }
    return s_hw[k];
}

/* 1.4.19: surround - the channel (s_cl / s_cr after its fader) to its speakers; the gains glide over the block */
static void sur_out(Channel *ch, const SurSetup *su, const SurAuto *sa, float t, const float *L, const float *R, unsigned n)
{
    float gl[SUR_MAX_SPK], gr[SUR_MAX_SPK], vis[5];
    sur_pair_gains(su, sa ? sa->p : NULL, sa ? sa->n : 0, t, gl, gr, vis);   /* 1.4.23: the same as the export */
    float az = vis[0], sp = vis[1], rx = vis[2], ry = vis[3], rw = vis[4];
    if (!ch->sur_init) {
        for (int k = 0; k < su->n; ++k) { ch->sur_g[0][k] = gl[k]; ch->sur_g[1][k] = gr[k]; }
        ch->sur_init = true;
    }
    float inv = 1.0f / (float)n;
    for (int k = 0; k < su->n; ++k) {
        float a0 = ch->sur_g[0][k], b0 = ch->sur_g[1][k];
        float da = (gl[k] - a0) * inv, db = (gr[k] - b0) * inv;
        ch->sur_g[0][k] = gl[k]; ch->sur_g[1][k] = gr[k];
        if (a0 == 0.0f && b0 == 0.0f && da == 0.0f && db == 0.0f) continue;
        int oo[62];
        int no = sur_mask_outputs(su->omask[k], su->out[k], oo);   /* 2.0: the Speaker Map (one or several outputs) */
        if (no <= 0) continue;
        float *d = hw_buf(oo[0], n);
        if (!d) continue;
        float *b = d;
        for (unsigned i = 0; i < n; ++i) { a0 += da; b0 += db; b[i] += L[i] * a0 + R[i] * b0; }
        for (int q = 1; q < no; ++q) {                       /* the same signal on the others too */
            float *e = hw_buf(oo[q], n);
            if (!e) continue;
            float x0 = ch->sur_g[0][k] - da * (float)n, y0 = ch->sur_g[1][k] - db * (float)n;
            for (unsigned i = 0; i < n; ++i) { x0 += da; y0 += db; e[i] += L[i] * x0 + R[i] * y0; }
        }
    }
    atomic_store_explicit(&ch->sur_vis_az, az, memory_order_relaxed);
    atomic_store_explicit(&ch->sur_vis_x, rx, memory_order_relaxed);
    atomic_store_explicit(&ch->sur_vis_y, ry, memory_order_relaxed);
    atomic_store_explicit(&ch->sur_vis_w, rw, memory_order_relaxed);
    atomic_store_explicit(&ch->sur_vis_spread, sp, memory_order_relaxed);
    atomic_store_explicit(&ch->sur_vis_on, true, memory_order_relaxed);
}

static void route_mask_add(RouteMask mask, const float *src, unsigned n)
{
    while (mask) {                                   /* only the set bits */
        int b = __builtin_ctzll(mask);
        mask &= mask - 1;
        if (b < 2 + MAX_HW_OUT) route_add(b, src, n);
    }
}

#define DC_TAIL   128     /* ~2.7 ms: fade-out of stopped/skipped audio */
#define DC_FADEIN 64      /* ~1.3 ms: fade-in at the start of started/skipped audio */

static inline float fa(float x) { return x < 0 ? -x : x; }

/* ===== 1.4.24: a multichannel clip - every channel of its file goes to its own output (mc_out + k), through the
 * channel's fader (no pan, no plugins, no warp/pitch). The same fades as a stereo clip (start/stop/seek, the queue
 * crossfade, a scene transition, the clip gain), as one gain curve for all its channels. ===== */
static float s_mc[MAX_BLOCK * STREAM_MAX_CH];
static float s_mg[MAX_BLOCK], s_mo[MAX_BLOCK];

/* returns true when the clip ended (faded out / the end of the file) */
static bool mc_block(Session *s, Clip *cl, int c, unsigned n, bool tail_alone, bool audible, bool graph,
                     bool *ch_clip, float *gl_out, float *gr_out)
{
    const int C = stream_channels(cl->stream);
    const float *rg = s_rg;
    size_t got;
    if (!tail_alone) {
        unsigned gen = atomic_load(&cl->stretch_gen);
        bool restarted = cl->dc_was_playing && gen != cl->dc_gen;
        if (!cl->dc_was_playing || restarted) {
            if (restarted) cl->dc_tail = DC_TAIL;
            cl->dc_fadein = (cl->q_launch && !restarted) ? 0 : DC_FADEIN;
        }
        cl->q_launch = false;
        cl->dc_gen = gen;
        cl->dc_was_playing = true;
    }
    if (tail_alone) {
        memset(s_mc, 0, (size_t)n * (size_t)C * sizeof(float));
        got = 0;
    } else if (cl->start_offset) {
        unsigned off = cl->start_offset < n ? cl->start_offset : n;
        memset(s_mc, 0, (size_t)off * (size_t)C * sizeof(float));
        got = off + stream_read(cl->stream, s_mc + (size_t)off * (size_t)C, n - off);
        cl->start_offset = 0;
    } else {
        got = stream_read(cl->stream, s_mc, n);
    }
    if (got < n) memset(s_mc + got * (size_t)C, 0, (size_t)(n - got) * (size_t)C * sizeof(float));
    for (unsigned i = 0; i < n; ++i) s_mg[i] = 1.0f;
    {   /* the clip gain (its pan does not apply: every channel has its place) */
        float gdb = atomic_load_explicit(&cl->cgain_db, memory_order_relaxed);
        if (gdb > CLIP_GAIN_MIN_DB) gdb += atomic_load_explicit(&cl->norm_db, memory_order_relaxed);
        float tg = gdb <= CLIP_GAIN_MIN_DB ? 0.0f : (gdb == 0.0f ? 1.0f : powf(10.0f, gdb / 20.0f));
        if (!cl->cg_set) { cl->cg_l = tg; cl->cg_set = true; }
        float g = cl->cg_l, d = (tg - g) / (float)n;
        if (g != 1.0f || d != 0.0f) for (unsigned i = 0; i < n; ++i) { g += d; s_mg[i] = g; }
        cl->cg_l = cl->cg_r = tg;
    }
    if (cl->dc_fadein && got > 0) {
        unsigned st = DC_FADEIN - cl->dc_fadein;
        size_t lim = got < cl->dc_fadein ? got : cl->dc_fadein;
        for (size_t i = 0; i < lim; ++i) {
            float t = ((float)(st + i) + 0.5f) / (float)DC_FADEIN;
            s_mg[i] *= 0.5f - 0.5f * cosf(t * (float)M_PI);
        }
        cl->dc_fadein -= (unsigned)lim;
    }
    bool fade_done = false;
    if (!tail_alone) {
        int xdir = atomic_load(&cl->xf_dir);
        if (xdir && atomic_load(&cl->stretch_gen) != cl->xf_gen) { atomic_store(&cl->xf_dir, 0); xdir = 0; }
        if (xdir) {
            double inv = 1.0 / (double)cl->xf_len;
            for (size_t i = 0; i < got; ++i) {
                long p = cl->xf_pos + (long)i;
                float g;
                if (p <= 0)                g = xdir > 0 ? 0.0f : 1.0f;
                else if (p >= cl->xf_len)  g = xdir > 0 ? 1.0f : 0.0f;
                else {
                    float t = (float)((double)p * inv) * (float)(M_PI * 0.5);
                    g = xdir > 0 ? sinf(t) : cosf(t);
                }
                s_mg[i] *= g;
            }
            cl->xf_pos += (long)n;
            if (cl->xf_pos >= cl->xf_len) { atomic_store(&cl->xf_dir, 0); if (xdir < 0) fade_done = true; }
            long pe = cl->xf_pos;
            if (pe > 0 && pe < cl->xf_len) {
                float t = (float)((double)pe / (double)cl->xf_len) * (float)(M_PI * 0.5);
                atomic_store(&cl->xf_vis, xdir > 0 ? sinf(t) : cosf(t));
                atomic_store(&cl->xf_vis_on, true);
            } else atomic_store(&cl->xf_vis_on, false);
        } else if (atomic_load_explicit(&cl->xf_vis_on, memory_order_relaxed)) atomic_store(&cl->xf_vis_on, false);
        long rq = atomic_exchange_explicit(&cl->tr_req_len, 0, memory_order_acq_rel);
        if (rq < 0) { cl->tr_on = false; cl->tr_g = 1.0f; }
        else if (rq > 0) {
            float from = atomic_load(&cl->tr_req_from), to = atomic_load(&cl->tr_req_to);
            if (from >= 0.0f) cl->tr_g = from;
            else if (!cl->tr_on) cl->tr_g = 1.0f;
            cl->tr_to = to;
            cl->tr_step = (to - cl->tr_g) / (float)rq;
            cl->tr_on = true;
        }
        if (cl->tr_on) {
            bool hold = atomic_load_explicit(&s->auto_hold, memory_order_relaxed);
            float g = cl->tr_g, st = cl->tr_step, to = cl->tr_to;
            for (unsigned i = 0; i < n; ++i) {
                if (!hold) { g += st; if ((st >= 0.0f && g >= to) || (st < 0.0f && g <= to)) g = to; }
                s_mg[i] *= sinf(g * (float)(M_PI * 0.5));
            }
            cl->tr_g = g;
            bool moving = g != to;
            atomic_store(&cl->xf_vis, sinf(g * (float)(M_PI * 0.5)));
            atomic_store(&cl->xf_vis_on, moving || hold);
            if (!moving && !hold) { cl->tr_on = false; atomic_store(&cl->xf_vis_on, false); if (g <= 0.0f) fade_done = true; }
        }
    }
    /* the gain on every channel, then the fade-out of the old sound (from its last values) */
    for (unsigned i = 0; i < n; ++i) {
        float g = s_mg[i];
        float *f = s_mc + (size_t)i * (size_t)C;
        for (int k = 0; k < C; ++k) f[k] *= g;
    }
    if (cl->dc_tail) {
        unsigned st = DC_TAIL - cl->dc_tail;
        size_t lim = n < cl->dc_tail ? n : cl->dc_tail;
        for (size_t i = 0; i < lim; ++i) {
            float t = ((float)(st + i) + 0.5f) / (float)DC_TAIL;
            float g = 0.5f + 0.5f * cosf(t * (float)M_PI);
            float *f = s_mc + i * (size_t)C;
            for (int k = 0; k < C; ++k) f[k] += cl->mc_last[k] * g;
        }
        cl->dc_tail -= (unsigned)lim;
        if (got < lim) got = lim;
    }
    /* to the outputs, through the channel's fader; the meters see the loudest channel */
    int first = atomic_load_explicit(&cl->mc_out, memory_order_relaxed);
    float pk = 0.0f;
    for (int k = 0; k < C; ++k) {
        float kp = 0.0f;
        for (size_t i = 0; i < got; ++i) {
            float v = s_mc[i * (size_t)C + (size_t)k] * rg[i];
            s_mo[i] = v;
            float a = fa(v);
            if (a > kp) kp = a;
        }
        if (kp > pk) pk = kp;
        if (!audible || got == 0) continue;
        if (graph) {                                    /* (graph mode: a channel has 2 ports - the first two) */
            if (k == 0) for (size_t i = 0; i < got; ++i) gl_out[i] += s_mo[i];
            if (k == 1) for (size_t i = 0; i < got; ++i) gr_out[i] += s_mo[i];
            continue;
        }
        int oo[62];
        int no = sur_mask_outputs(cl->mc_map[k], first + k, oo);   /* 2.0: the Speaker Map */
        for (int q = 0; q < no; ++q) {
            float *d = hw_buf(oo[q], n);
            if (d) for (size_t i = 0; i < got; ++i) d[i] += s_mo[i];
        }
    }
    if (pk > s_chpeak[c]) s_chpeak[c] = pk;
    if (pk * PAN_COMP > s_chpk_l[c]) s_chpk_l[c] = pk * PAN_COMP;
    if (pk * PAN_COMP > s_chpk_r[c]) s_chpk_r[c] = pk * PAN_COMP;
    if (pk > 1.0f) *ch_clip = true;
    if (got > 0) for (int k = 0; k < C; ++k) cl->mc_last[k] = s_mc[(got - 1) * (size_t)C + (size_t)k];
    if (tail_alone) return false;
    return fade_done || stream_finished(cl->stream);
}

/* the stretch pulls audio from the clip's stream */
static size_t pull_stream(void *ud, float *out, size_t n)
{
    return stream_read((ClipStream *)ud, out, n);
}

/* Reads n frames from the clip: directly from the stream or (with warp on or a pitch shift) through the stretch. */
static size_t clip_read(Clip *cl, float *out, unsigned n)
{
    Stretch *st = cl->stretch;
    if (!atomic_load_explicit(&cl->stretch_on, memory_order_acquire) || !st) {
        if (cl->stretch_live && st) {
            /* warp was just turned off: the background thread must let go of the stream before we read it ourselves */
            if (!stretch_release(st)) { memset(out, 0, (size_t)n * 2 * sizeof(float)); return n; }
            cl->stretch_live = false;
        }
        return stream_read(cl->stream, out, n);
    }
    unsigned gen = atomic_load(&cl->stretch_gen);
    if (!cl->stretch_live || gen != cl->stretch_seen) {     /* new start / seek / just turned on */
        stretch_reset(st);
        cl->stretch_seen = gen;
        cl->stretch_live = true;
    }
    cl->st_speed = session_clip_speed(cl);
    return stretch_process(st, cl->st_speed, out, n, pull_stream, cl->stream);
}

/* The same, but through the path chosen by the caller (used for the last block of the OLD path when warp
 * is switched on/off while playing: it is faded out, then the new path is faded in). */
static size_t clip_read_path(Clip *cl, float *out, unsigned n, bool via_stretch)
{
    Stretch *st = cl->stretch;
    if (via_stretch && st && cl->stretch_live)
        return stretch_process(st, cl->st_speed > 0.0 ? cl->st_speed : session_clip_speed_warp(cl), out, n, pull_stream, cl->stream);
    if (!via_stretch && !(cl->stretch_live && st)) return stream_read(cl->stream, out, n);
    memset(out, 0, (size_t)n * 2 * sizeof(float));      /* the old path is not available any more: silence */
    return n;
}

/* Has the clip ended: with stretch on a background thread — when the tail has been played too. */
static bool clip_finished(Clip *cl)
{
    if (cl->stretch_live && cl->stretch && stretch_threaded(cl->stretch))
        return stretch_finished(cl->stretch);
    return stream_finished(cl->stream);
}

/* Position for display: with stretch part of the audio has been pulled but not heard yet. */
static size_t clip_heard_pos(Clip *cl)
{
    size_t p = stream_position(cl->stream);
    if (cl->stretch_live && cl->stretch) {
        size_t pend = stretch_pending(cl->stretch);
        size_t lo = atomic_load(&cl->start_marker);
        if (atomic_load(&cl->loop)) {
            size_t ls = atomic_load(&cl->loop_start);
            if (ls < lo) lo = ls;
        }
        if (p >= lo + pend) p -= pend;              /* right after jumping back to the loop start we simply do not subtract */
    }
    return p;
}

/* Step 36: the pan is a "balance" - in the middle BOTH sides are exactly 1.0 (0 dB), i.e. what is in the file
 * is what comes out (for an external mixer: -20 dB in the program = -20 dB at its input). To one side the other side fades
 * (cos), while this one stays 1.0. Before: equal power -> -3 dB in the middle. */
static inline void pan_law(float p, float *pl, float *pr)
{
    if (p > 0.0f)      { *pl = cosf(p * (float)(M_PI * 0.5)); *pr = 1.0f; }
    else if (p < 0.0f) { *pl = 1.0f; *pr = cosf(-p * (float)(M_PI * 0.5)); }
    else               { *pl = 1.0f; *pr = 1.0f; }
}

/* Volume + pan for n frames of the channel. If the knobs stay still
 * (the usual case) — compute pow/cos/sin ONCE, not for every frame. */
static void fill_gain_pan(Channel *ch, unsigned n)
{
    float tg = atomic_load(&ch->gain);
    float g  = atomic_load(&ch->smooth_gain);
    float tp = atomic_load(&ch->pan);
    float p  = atomic_load(&ch->smooth_pan);

    if (fabsf(tg - g) < SNAP_THRESH && fabsf(tp - p) < SNAP_THRESH) {
        g = tg;
        p = tp;
        float rg    = session_pos_to_gain(g);
        float pl, pr;
        pan_law(p, &pl, &pr);
        for (unsigned i = 0; i < n; ++i) { s_rg[i] = rg; s_pl[i] = pl; s_pr[i] = pr; }
    } else {
        for (unsigned i = 0; i < n; ++i) {
            float d = tg - g;
            g = fa(d) < SNAP_THRESH ? tg : g + d * SMOOTH_COEF;
            float pd = tp - p;
            p = fa(pd) < SNAP_THRESH ? tp : p + pd * SMOOTH_COEF;

            s_rg[i] = session_pos_to_gain(g);
            pan_law(p, &s_pl[i], &s_pr[i]);
        }
    }
    atomic_store(&ch->smooth_gain, g);
    atomic_store(&ch->smooth_pan, p);
}

static bool cl_threaded_live(Clip *cl)
{
    return cl->stretch_live && cl->stretch && stretch_threaded(cl->stretch);
}

/* Queue: if "now playing" ends in this block, start the prepared next one exactly from this sample. */
static Clip *q_at(Session *s, int idx)
{
    if (idx < 0) return NULL;
    int ch = idx / MAX_SCENES, sc = idx % MAX_SCENES;
    if (ch >= s->channel_count || sc >= s->scene_count) return NULL;
    Clip *cl = &s->channels[ch].clips[sc];
    if (!atomic_load(&cl->has_clip) || atomic_load(&cl->is_note) || !cl->stream) return NULL;
    return cl;
}

#define WSW_FADEIN 480    /* ~10 ms: fade-in of the new sound after warp is switched on/off while playing */

static void queue_launch(Session *s, unsigned n)
{
    int nx = atomic_load(&s->q_next);
    if (nx < 0) return;
    int an = atomic_load(&s->q_anchor);
    if (an == nx) return;
    Clip *a = q_at(s, an), *b = q_at(s, nx);
    if (!a || !b || !atomic_load(&a->playing) || atomic_load(&a->loop)) return;
    size_t end = atomic_load(&a->end_marker);
    size_t a_len = __atomic_load_n(&a->wav.frame_count, __ATOMIC_RELAXED);   /* the UI may change it (cutting) */
    if (end == 0 || end > a_len) end = a_len;

    long xf = atomic_load(&s->xfade_frames);
    if (xf > 0) {
        /* ===== Crossfade: b starts xf frames before a goes silent; a fades out, b fades in (equal power) ===== */
        size_t ae = atomic_load(&a->aud_end);
        if (ae > 0 && ae < end) end = ae;                  /* the silence at the end does not count */
        size_t heard = clip_heard_pos(a);
        double sp_a = a->stretch_live ? session_clip_speed(a) : 1.0;
        double rem = end > heard ? (double)(end - heard) / sp_a : 0.0;   /* output frames to the end */
        if (rem - (double)xf >= (double)n) return;         /* still too early */
        if (!atomic_compare_exchange_strong(&s->q_next, &nx, -1)) return;
        double off = rem - (double)xf;
        if (off < 0.0) off = 0.0;
        long len = (long)(rem < (double)xf ? rem : (double)xf);
        /* not longer than half of b (otherwise the next transition would start before this one ends) */
        size_t be = atomic_load(&b->end_marker), bp = stream_position(b->stream);
        size_t b_len = __atomic_load_n(&b->wav.frame_count, __ATOMIC_RELAXED);
        if (be == 0 || be > b_len) be = b_len;
        double sp_b = atomic_load(&b->warp) ? session_clip_speed(b) : 1.0;
        double blen = be > bp ? (double)(be - bp) / sp_b : 0.0;
        if ((double)len > blen * 0.5) len = (long)(blen * 0.5);
        if (len < 1) len = 1;
        b->start_offset = (unsigned)off;
        b->xf_len = len;  b->xf_pos = -(long)off;  b->xf_gen = atomic_load(&b->stretch_gen);
        atomic_store(&b->xf_dir, +1);
        a->xf_len = len;  a->xf_pos = -(long)off;  a->xf_gen = atomic_load(&a->stretch_gen);
        atomic_store(&a->xf_dir, -1);
        atomic_store(&b->ended, false);
        b->q_launch = true;
        atomic_store(&b->playing, true); atomic_store(&b->tr_out, false);
        atomic_store(&s->q_launched, nx + 1);
        return;
    }

    /* how many output frames remain until the end of a's music */
    double rem;
    if (cl_threaded_live(a)) {
        long fe = stretch_frames_to_end(a->stretch);    /* exact: known once the background thread reaches the end */
        if (fe < 0) return;                             /* the end has not been read yet -> there are at least ~100 ms */
        rem = (double)fe;
    } else {
        size_t pos = stream_position(a->stream);
        rem = end > pos ? (double)(end - pos) : 0.0;
        if (a->stretch_live) rem /= session_clip_speed(a);
    }
    if (rem >= (double)n) return;
    if (!atomic_compare_exchange_strong(&s->q_next, &nx, -1)) return;
    b->start_offset = (unsigned)rem;
    atomic_store(&b->ended, false);
    b->q_launch = true;                         /* seamless continuation -> no fade-in at the start */
    atomic_store(&b->playing, true); atomic_store(&b->tr_out, false);
    atomic_store(&s->q_launched, nx + 1);
}

/* ===== 1.1: quantized launch (audio thread) =====
 * The clips that wait (ql_state) start/stop/restart exactly at their beat: inside this block at the right sample. */
static void ql_audio_stop(Clip *o)
{
    atomic_store(&o->playing, false);
    atomic_store(&o->paused, false);
    if (o->stretch) stretch_release(o->stretch);
    atomic_store(&o->ql_stopped, true);               /* the UI finishes it (stream) */
}

static void ql_process(Session *s, unsigned n)
{
    if (atomic_load_explicit(&s->ql_pending, memory_order_acquire) <= 0) return;
    float T = atomic_load(&s->tempo);
    if (!(T > 0.0f)) T = 120.0f;
    double fpb = 60.0 * (double)(s->sample_rate > 0 ? s->sample_rate : 48000) / (double)T;   /* frames per beat */
    double tp = atomic_load(&s->tp_beats);
    for (int c = 0; c < s->channel_count; ++c) {
        Channel *ch = &s->channels[c];
        for (int sc = 0; sc < s->scene_count; ++sc) {
            Clip *cl = &ch->clips[sc];
            int st = atomic_load_explicit(&cl->ql_state, memory_order_acquire);
            if (!st) continue;
            double fu = floor((atomic_load(&cl->ql_beat) - tp) * fpb + 0.5);   /* nearest sample (the beat count is a sum of doubles) */
            if (fu >= (double)n) continue;                 /* not in this block yet */
            if (!atomic_compare_exchange_strong(&cl->ql_state, &st, 0)) continue;
            atomic_fetch_sub(&s->ql_pending, 1);
            unsigned off = fu > 0.0 ? (unsigned)fu : 0;
            if (off >= n) off = n - 1;
            if (st == 1) {
                if (!atomic_load(&cl->has_clip) || (!cl->stream && !atomic_load(&cl->is_midi))) continue;
                for (int k = 0; k < s->scene_count; ++k) {  /* one clip per channel: what played here stops now */
                    Clip *o = &ch->clips[k];
                    if (o != cl && atomic_load(&o->playing)) ql_audio_stop(o);
                }
                cl->start_offset = off;
                cl->q_launch = false;
                atomic_store(&cl->ended, false);
                atomic_store(&cl->playing, true); atomic_store(&cl->tr_out, false);
            } else if (st == 2) {
                ql_audio_stop(cl);
            } else if (st == 3 && atomic_load(&cl->is_midi)) {  /* 1.3: a MIDI clip restarts exactly here */
                atomic_fetch_add(&cl->m_gen, 1);
                cl->start_offset = off;
            } else if (st == 3) {
                atomic_store(&cl->ql_restart_now, true);    /* a playing clip from the start: the UI seeks it */
            }
        }
    }
}

/* the transport: runs while something plays (pause = it stands), back to 0 when everything has stopped */
static void transport_advance(Session *s, unsigned n)
{
    if (atomic_exchange(&s->tp_reset, false)) { atomic_store(&s->tp_running, false); atomic_store(&s->tp_beats, 0.0); }
    session_tempo_auto_tick(s);                         /* 2.2: the master tempo line (nothing to do when it is off) */
    bool any = false, paused = false;
    for (int c = 0; c < s->channel_count && !any; ++c)
        for (int sc = 0; sc < s->scene_count; ++sc) {
            Clip *cl = &s->channels[c].clips[sc];
            if (!atomic_load_explicit(&cl->playing, memory_order_relaxed)) {
                if (atomic_load_explicit(&cl->paused, memory_order_relaxed)) paused = true;
                continue;
            }
            any = true; break;
        }
    if (!any && atomic_load_explicit(&s->rec_active, memory_order_relaxed) > 0)   /* 1.4: a recording runs the count too */
        for (int i = 0; i < MAX_REC && !any; ++i) { int st = atomic_load(&s->rec[i].state); any = st == REC_ON || st == REC_STOPPING; }
    if (any) {
        float T = atomic_load(&s->tempo);
        if (!(T > 0.0f)) T = 120.0f;
        double fpb = 60.0 * (double)(s->sample_rate > 0 ? s->sample_rate : 48000) / (double)T;
        if (atomic_load(&s->tp_running)) atomic_store(&s->tp_beats, atomic_load(&s->tp_beats) + (double)n / fpb);
        else {
            double st = atomic_exchange(&s->tp_start, 0.0);   /* 1.3.1: a MIDI clip played from a beat: the count follows it */
            atomic_store(&s->tp_beats, st + (double)n / fpb); atomic_store(&s->tp_running, true);
        }
    } else if (!paused && atomic_load(&s->ql_pending) <= 0) {
        atomic_store(&s->tp_running, false);
        atomic_store(&s->tp_beats, 0.0);
    }
}

/* ===== 1.3.1: the metronome =====
 * A short "tick" on every beat of the transport (higher and louder on the 1st beat of the bar), added to the master
 * output after its volume (so it is heard even with the master turned down; it is not in the meters). The beats of
 * this block are [tp_beats - n/fpb, tp_beats): in both modes this runs right after transport_advance for the same
 * frames (graph mode: the master node runs in the same cycle as the channels). */
static long long s_met_last = -1;                       /* the last beat that clicked */
static double    s_met_ph, s_met_w;                     /* sine phase / step */
static unsigned  s_met_left, s_met_pos;                 /* frames still to play / already played of the tick */
static float     s_met_amp;
static int       s_met_num = 4;                         /* 1.4.8: beats in a bar (the accent) */
static double    s_met_end = -1.0;                      /* graph mode: the beat at the end of this part of the cycle */
#define MET_LEN_S 0.045

static void metro_add(Session *s, float *oL, float *oR, unsigned n)
{
    int sr = s->sample_rate > 0 ? s->sample_rate : 48000;
    bool on = atomic_load_explicit(&s->metronome, memory_order_relaxed);
    bool run = atomic_load_explicit(&s->tp_running, memory_order_relaxed);
    if (!run) s_met_last = -1;
    long long kfire = -1; unsigned ffire = 0;
    if (on && run) {
        float T = atomic_load(&s->tempo);
        if (!(T > 0.0f)) T = 120.0f;
        /* 1.4.8: counted in the beats of the time signature (7/8: eighths, accent every 7th) */
        double unit = 4.0 / (double)(atomic_load_explicit(&s->sig_den, memory_order_relaxed) > 0 ? atomic_load_explicit(&s->sig_den, memory_order_relaxed) : 4);
        s_met_num = atomic_load_explicit(&s->sig_num, memory_order_relaxed) > 0 ? atomic_load_explicit(&s->sig_num, memory_order_relaxed) : 4;
        double bpf = (double)T / (60.0 * (double)sr) / unit;
        double b1 = (s_met_end >= 0.0 ? s_met_end : atomic_load(&s->tp_beats)) / unit, b0 = b1 - (double)n * bpf;
        long long k = (long long)ceil(b0 - 1e-7);
        if (k < 0) k = 0;
        if (k <= s_met_last) k = s_met_last + 1;
        if ((double)k < b1 - 1e-9) {
            double fr = ((double)k - b0) / bpf;
            kfire = k; ffire = fr <= 0.0 ? 0 : fr >= n ? n - 1 : (unsigned)fr;
            s_met_last = k;
        }
    }
    for (unsigned i = 0; i < n; ++i) {
        if (kfire >= 0 && i == ffire) {
            bool acc = kfire % s_met_num == 0;
            s_met_w = 2.0 * M_PI * (acc ? 1760.0 : 1320.0) / (double)sr;
            s_met_amp = acc ? 0.55f : 0.35f;
            s_met_ph = 0.0; s_met_pos = 0; s_met_left = (unsigned)(MET_LEN_S * sr);
        }
        if (!s_met_left) continue;
        double t = (double)s_met_pos / (double)sr;
        double env = (t < 0.001 ? t / 0.001 : 1.0) * exp(-t / 0.011);   /* 1 ms attack (no click), fast decay */
        float v = (float)(sin(s_met_ph) * env) * s_met_amp;
        s_met_ph += s_met_w;
        ++s_met_pos; --s_met_left;
        oL[i] += v; oR[i] += v;
    }
}

/* Master: volume (smoothed), balance, metering. Input L/R -> output oL/oR (no clipping). May write into the same buffers. */
/* 1.4.17: Export Scene - the master into the ring, from the first block in which the scene plays */
/* how many frames of this block go into the capture (0 = not now); starts with the scene's first sound */
static size_t capture_take(Session *s, Capture *c, unsigned n)
{
    if (!atomic_load(&c->started)) {
        bool any = false;
        for (int ch = 0; ch < s->channel_count && !any; ++ch) {
            Clip *cl = &s->channels[ch].clips[c->scene];
            if (atomic_load(&cl->has_clip) && atomic_load(&cl->playing)) any = true;
        }
        if (!any) return 0;
        atomic_store(&c->started, true);
    }
    long left = atomic_load(&c->left);
    size_t m = (long)n < left ? n : (size_t)(left > 0 ? left : 0);
    size_t w = atomic_load(&c->w), r = atomic_load(&c->r);
    if (c->cap - (w - r) < m) { atomic_store(&c->overflow, true); m = c->cap - (w - r); }
    return m;
}
static void capture_done(Capture *c, size_t m)
{
    atomic_store_explicit(&c->w, atomic_load(&c->w) + m, memory_order_release);
    atomic_fetch_sub(&c->left, (long)m);
}

/* 1.4.23: all outputs - the master before the metronome is kept here until the outputs are put together */
static float s_capL[MAX_BLOCK], s_capR[MAX_BLOCK];
static unsigned s_cap_n;

static void capture_push(Session *s, const float *L, const float *R, unsigned n)
{
    Capture *c = atomic_load_explicit(&s->capture, memory_order_acquire);
    if (!c || !atomic_load_explicit(&c->on, memory_order_acquire)) return;
    if (c->nch > 0) {                                   /* the outputs come later (capture_push_outputs) */
        memcpy(s_capL, L, n * sizeof(float)); memcpy(s_capR, R, n * sizeof(float));
        s_cap_n = n;
        return;
    }
    size_t m = capture_take(s, c, n);
    if (!m) return;
    size_t w = atomic_load(&c->w);
    for (size_t i = 0; i < m; ++i) {
        size_t k = (w + i) % c->cap;
        c->ring[k * 2] = L[i];
        c->ring[k * 2 + 1] = R[i];
    }
    capture_done(c, m);
}

/* 1.4.23: Export Scene in surround - every output 1 .. nch as it plays: the channels routed to it (also their
 * surround speakers) + the master where it goes (before the metronome); before the clipping to +-1 */
static void capture_push_outputs(Session *s, unsigned n, bool simple, RouteMask ml, RouteMask mr)
{
    Capture *c = atomic_load_explicit(&s->capture, memory_order_acquire);
    if (!c || !atomic_load_explicit(&c->on, memory_order_acquire) || c->nch <= 0 || s_cap_n != n) return;
    s_cap_n = 0;
    size_t m = capture_take(s, c, n);
    if (!m) return;
    size_t w = atomic_load(&c->w);
    int nch = c->nch;
    for (size_t i = 0; i < m; ++i) {
        float *d = c->ring + ((w + i) % c->cap) * (size_t)nch;
        for (int k = 0; k < nch; ++k) {
            float v = 0.0f;
            if (!simple && k < MAX_HW_OUT && (s_hw_used & RBIT(k))) v = s_hw[k][i];
            if (simple) { if (k == 0) v += s_capL[i]; else if (k == 1) v += s_capR[i]; }
            else {
                if (ml & RBIT(k)) v += s_capL[i];
                if (mr & RBIT(k)) v += s_capR[i];
            }
            d[k] = v == v ? v : 0.0f;
        }
    }
    capture_done(c, m);
}

static void master_block(Session *s, const float *inL, const float *inR, float *oL, float *oR, unsigned n,
                         float *master_peak, float *mpk_l, float *mpk_r)
{
    float mt = atomic_load(&s->master_muted) ? 0.0f : atomic_load(&s->master_gain);   /* MUTE = smoothly to 0 */
    float mc = atomic_load(&s->master_smooth_gain);
    float mpt = atomic_load(&s->master_pan), mp = atomic_load(&s->master_smooth_pan);
    if (!(mpt == mpt)) mpt = 0.0f;
    bool  settled = fa(mt - mc) < SNAP_THRESH;
    float mg_const = 0.0f;
    if (settled) { mc = mt; mg_const = session_pos_to_gain(mc); }
    bool clip = false;

    for (unsigned i = 0; i < n; ++i) {
        float mg;
        if (settled) {
            mg = mg_const;
        } else {
            float d = mt - mc;
            mc = fa(d) < SNAP_THRESH ? mt : mc + d * SMOOTH_COEF;
            mg = session_pos_to_gain(mc);
        }
        float L = inL[i] * mg;
        float R = inR[i] * mg;
        if (mp != mpt || mp != 0.0f) {          /* balance: the centre is 1:1, to one side the other side decreases */
            float d = mpt - mp;
            mp = fa(d) < SNAP_THRESH ? mpt : mp + d * SMOOTH_COEF;
            if (mp > 0.0f) L *= 1.0f - mp; else R *= 1.0f + mp;
        }
        if (!(L == L)) L = 0.0f;                /* last line of defence: NaN never reaches the speakers */
        if (!(R == R)) R = 0.0f;

        float a = fa(L) > fa(R) ? fa(L) : fa(R);
        if (a > *master_peak) *master_peak = a;
        if (a > 1.0f) clip = true;                  /* step 36c: this gets clipped at the output */
        if (fa(L) > *mpk_l) *mpk_l = fa(L);
        if (fa(R) > *mpk_r) *mpk_r = fa(R);
        oL[i] = L;
        oR[i] = R;
    }
    atomic_store(&s->master_smooth_gain, mc);
    atomic_store(&s->master_smooth_pan, mp);
    if (clip) atomic_store(&s->master_clipped, true);
    capture_push(s, oL, oR, n);                     /* 1.4.17: Export Scene (before the metronome: no click in it) */
    metro_add(s, oL, oR, n);
}

static inline float clip1(float v)
{
    if (!(v == v)) return 0.0f;
    return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
}

/* gouts != NULL -> graph mode (PipeWire, step 28): every channel (after volume/pan/mute) goes into its
 * 2 buffers gouts[2c], gouts[2c+1] (from position goff); the routing and the master are links in the graph -> not done here. */
/* ===== 1.2: MIDI for the instruments =====
 * At the start of a block the audio thread takes everything that came (keyboard, computer keys) and sorts it per
 * channel: a note-on goes to the armed channel (midi_target) and that channel is remembered for the note, so its
 * note-off goes to the SAME channel even if another channel was selected meanwhile (no hanging notes). */
static QMidiEv s_chev[MAX_CHANNELS][QMIDI_MAX];
static int     s_chn[MAX_CHANNELS];
static uint64_t s_held[16][128];                 /* 2.1: the channels (bits) that got the note-on, 0 = not held */

static void ch_ev_at(int c, unsigned frame, const unsigned char *m)
{
    if (c < 0 || c >= MAX_CHANNELS || s_chn[c] >= QMIDI_MAX) return;
    QMidiEv *e = &s_chev[c][s_chn[c]++];
    e->frame = frame;
    memcpy(e->d, m, 3);
}
static void ch_ev(int c, const unsigned char *m) { ch_ev_at(c, 0, m); }

/* ===== 1.3: MIDI clips =====
 * Every block: the notes of a playing MIDI clip that fall into this block become MIDI events for its channel, at the
 * exact frame (the beat comes from the master tempo). The keys that sound are remembered (m_off = their end), so
 * stopping, looping or editing never leaves a hanging note. */
static void mclip_off(int c, Clip *cl, int key, unsigned frame)
{
    unsigned char o[3] = { 0x80, (unsigned char)key, 0 };
    ch_ev_at(c, frame, o);
    cl->m_off[key] = -1.0f;
}
static void mclip_all_off(int c, Clip *cl, unsigned frame)
{
    for (int k = 0; k < 128; ++k) if (cl->m_off[k] >= 0.0f) mclip_off(c, cl, k, frame);
}

static void mclip_block(Session *s, int c, Clip *cl, unsigned n)
{
    bool here = atomic_load_explicit(&cl->has_clip, memory_order_acquire) && atomic_load(&cl->is_midi);
    bool pl = here && atomic_load(&cl->playing);
    if (!pl) {
        if (cl->m_live) { mclip_all_off(c, cl, 0); cl->m_live = false; }
        return;
    }
    MidiSeq *m = atomic_load_explicit(&cl->mseq, memory_order_acquire);
    if (!m) return;
    unsigned f = cl->start_offset;
    cl->start_offset = 0;
    if (f >= n) f = n - 1;
    unsigned g = atomic_load(&cl->m_gen);
    if (g != cl->m_gen_seen) {                          /* a new start: from the beginning */
        mclip_all_off(c, cl, f);
        cl->m_gen_seen = g;
        cl->mpos = atomic_load(&cl->m_seek_gen) == g ? atomic_load(&cl->m_seek) : 0.0;   /* 1.3.1: play from a beat */
    }
    if (!cl->m_live) for (int k = 0; k < 128; ++k) cl->m_off[k] = -1.0f;   /* first block after a stop / pause */
    cl->m_live = true;
    float T = atomic_load(&s->tempo);
    if (!(T > 0.0f)) T = 120.0f;
    double bpf = (double)T / (60.0 * (double)(s->sample_rate > 0 ? s->sample_rate : 48000));   /* beats per frame */
    double L = m->length > 0.25f ? m->length : 0.25;
    bool loop = atomic_load(&cl->loop);
    double pos = cl->mpos;
    if (pos >= L) pos = 0.0;
    while (f < n) {
        double end = pos + (double)(n - f) * bpf;
        bool wrap = end >= L;
        double seg = wrap ? L : end;
#define FR(b) ({ double fr_ = (double)f + ((b) - pos) / bpf; unsigned u_ = fr_ <= (double)f ? f : (unsigned)fr_; u_ >= n ? n - 1 : u_; })
        for (int k = 0; k < 128; ++k)                   /* notes that end inside this part */
            if (cl->m_off[k] >= 0.0f && cl->m_off[k] < seg) mclip_off(c, cl, k, FR((double)cl->m_off[k]));
        int lo = 0, hi = m->n;                          /* the first note that starts at pos or later */
        while (lo < hi) { int mid = (lo + hi) / 2; if ((double)m->note[mid].start < pos) lo = mid + 1; else hi = mid; }
        for (int i = lo; i < m->n && (double)m->note[i].start < seg; ++i) {
            const MNote *q = &m->note[i];
            unsigned fr = FR((double)q->start);
            if (cl->m_off[q->key] >= 0.0f) mclip_off(c, cl, q->key, fr);   /* the same key again: end the old one first */
            unsigned char on[3] = { 0x90, q->key, q->vel ? q->vel : 1 };
            ch_ev_at(c, fr, on);
            double e2 = (double)q->start + (double)q->len;
            cl->m_off[q->key] = (float)(e2 < L ? e2 : L);
        }
        if (!wrap) { pos = end; break; }
        unsigned fb = FR(L);                            /* the end of the clip inside this block */
#undef FR
        mclip_all_off(c, cl, fb);
        if (!loop) {                                    /* plays once, then stops by itself */
            atomic_store(&cl->ended, true);
            atomic_store(&cl->playing, false);
            cl->m_live = false;
            pos = 0.0;
            break;
        }
        pos = 0.0;
        if (fb <= f) fb = f + 1;                        /* always forward */
        f = fb;
    }
    cl->mpos = pos;
    atomic_store_explicit(&cl->mpos_vis, pos, memory_order_relaxed);
}

static void sort_ev(QMidiEv *e, int n)                  /* by frame, keeping the order of equal ones */
{
    for (int i = 1; i < n; ++i) {
        QMidiEv x = e[i];
        int j = i - 1;
        while (j >= 0 && e[j].frame > x.frame) { e[j + 1] = e[j]; --j; }
        e[j + 1] = x;
    }
}

static void midi_route(Session *s)
{
    int nch = s->channel_count;
    for (int c = 0; c < nch; ++c) s_chn[c] = 0;
    if (atomic_exchange(&s->midi_panic, false)) {         /* all notes off + pedal up, on every channel */
        for (int mc = 0; mc < 16; ++mc)                    /* first a real note-off for every held note (some plugins ignore CC 123) */
            for (int k = 0; k < 128; ++k)
                for (int c = 0; c < nch && s_held[mc][k]; ++c)
                    if ((s_held[mc][k] >> c) & 1u) { unsigned char o[3] = { (unsigned char)(0x80 | mc), (unsigned char)k, 0 }; ch_ev(c, o); }
        for (int c = 0; c < nch; ++c)
            for (int mc = 0; mc < 16; ++mc) {
                unsigned char a[3] = { (unsigned char)(0xB0 | mc), 64, 0 }, b[3] = { (unsigned char)(0xB0 | mc), 123, 0 };
                ch_ev(c, a); ch_ev(c, b);
            }
        memset(s_held, 0, sizeof s_held);
        for (int c = 0; c < nch; ++c)                      /* 1.3: the keys held by MIDI clips too */
            for (int sc = 0; sc < s->scene_count; ++sc) {
                Clip *cl = &s->channels[c].clips[sc];
                if (cl->m_live) mclip_all_off(c, cl, 0);
            }
        return;                     /* new notes wait for the next block: "all notes off" must not cut them (VST3 order) */
    }
    unsigned char raw[512][5];
    int n = midiq_pop(raw, 512);
    if (n <= 0) return;
    int armed = atomic_load(&s->midi_target);
    if (armed >= nch) armed = -1;
    bool block = atomic_load(&s->midi_block);
    /* 2.1: channels with their own MIDI input (Routing > Inputs) hear their device always; the others (mode 0)
     * as before: only the selected / armed instrument channel. A note from a device that a channel listens to does
     * not also go to the selected channel (one keyboard = one instrument). */
    int nown = 0, own[MAX_CHANNELS], omode[MAX_CHANNELS], otag[MAX_CHANNELS], ochan[MAX_CHANNELS];
    for (int c = 0; c < nch; ++c) {
        int md = atomic_load_explicit(&s->channels[c].midi_in_mode, memory_order_relaxed);
        if (md == 0) continue;
        own[nown] = c; omode[nown] = md;
        otag[nown] = atomic_load_explicit(&s->channels[c].midi_in_tag, memory_order_relaxed);
        ochan[nown] = atomic_load_explicit(&s->channels[c].midi_in_chan, memory_order_relaxed);
        ++nown;
    }
    bool armed_follows = armed >= 0 && atomic_load_explicit(&s->channels[armed].midi_in_mode, memory_order_relaxed) == 0;
    for (int i = 0; i < n; ++i) {
        unsigned char *m = raw[i];
        unsigned st = m[0] & 0xF0, mc = m[0] & 0x0F, key = m[1] & 0x7F;
        bool free_in = (m[3] & 0x80) != 0;              /* 1.4.6: an input only for playing (not bound to pads) */
        int direct = (m[3] & 0x7F) ? (m[3] & 0x7F) - 1 : -1;   /* 1.3: the editor's preview goes to its own channel */
        int tag = m[4];
        if (direct >= nch) continue;
        /* the channels this message goes to */
        uint64_t to = 0;
        if (direct >= 0) to = 1ull << direct;
        else {
            for (int k = 0; k < nown; ++k) {
                if (ochan[k] && ochan[k] - 1 != (int)mc) continue;
                if (omode[k] == 2 && (tag == 0 || otag[k] != tag)) continue;
                if (omode[k] == 1 && tag == 0) continue;        /* the computer keyboard follows the selection */
                to |= 1ull << own[k];
            }
            if (!to && armed_follows) to = 1ull << armed;
        }
        if (st == 0x90 && m[2] > 0) {
            bool bound = direct < 0 && !free_in && ((atomic_load_explicit(&s->midi_bound[key >> 5], memory_order_relaxed) >> (key & 31)) & 1u);
            if (bound || (block && direct < 0 && !free_in) || !to) continue;   /* a pad bound to a clip/button does not play notes */
            uint64_t old = s_held[mc][key] & ~to;           /* still sounding on other channels: end it there */
            for (int c = 0; c < nch && old; ++c)
                if ((old >> c) & 1u) { unsigned char off[3] = { (unsigned char)(0x80 | mc), (unsigned char)key, 0 }; ch_ev(c, off); }
            s_held[mc][key] = to;
            for (int c = 0; c < nch; ++c) if ((to >> c) & 1u) ch_ev(c, m);
        } else if (st == 0x80 || st == 0x90) {
            uint64_t h = s_held[mc][key];
            s_held[mc][key] = 0;
            for (int c = 0; c < nch; ++c) if ((h >> c) & 1u) ch_ev(c, m);
        } else if (to) {
            if (st == 0xB0 && (key == 123 || key == 120)) {        /* "all notes off" from the keyboard: forget the held ones */
                for (int k = 0; k < 128; ++k) s_held[mc][k] &= ~to;
            }
            for (int c = 0; c < nch; ++c) if ((to >> c) & 1u) ch_ev(c, m);   /* CC (pedal, mod wheel), pitch bend, aftertouch... */
        }
    }
}

/* ===== 1.4: the sound card's input and recording ===== */
static const float *s_in = NULL;                 /* the input of this callback (interleaved), NULL = none */
static int          s_in_ch = 0;
static unsigned     s_in_off = 0;                /* where the current sub-block starts in it */
static unsigned     s_in_frames = 0;

void mixer_set_input(const float *in, int in_ch, unsigned long frames)
{
    s_in = in_ch > 0 ? in : NULL;
    s_in_ch = in_ch;
    s_in_frames = (unsigned)frames;
    s_in_off = 0;
}

static const float *const *s_gin = NULL;          /* 2.2: the channels' own inputs (graph mode) */
static int          s_gin_n = 0;
static unsigned     s_gin_frames = 0;
void mixer_set_channel_inputs(const float *const *ins, int nins, unsigned long frames)
{
    s_gin = nins > 0 ? ins : NULL;
    s_gin_n = nins;
    s_gin_frames = (unsigned)frames;
}

/* input k of frame i of the current sub-block (0 if there is no such input) */
static inline float in_at(unsigned i, int k)
{
    if (!s_in || k < 0 || k >= s_in_ch || s_in_off + i >= s_in_frames) return 0.0f;
    return s_in[(size_t)(s_in_off + i) * (size_t)s_in_ch + (size_t)k];
}

/* 2.2: what channel c hears at frame i of the sub-block: its own inputs (graph mode) or the chosen card inputs */
static inline void chan_in(int c, int first, bool stereo, unsigned i, float *l, float *r)
{
    if (s_gin) {
        unsigned at = s_in_off + i;
        const float *a = 2 * c < s_gin_n ? s_gin[2 * c] : NULL, *b = 2 * c + 1 < s_gin_n ? s_gin[2 * c + 1] : NULL;
        *l = (a && at < s_gin_frames) ? a[at] : 0.0f;
        *r = (b && at < s_gin_frames) ? b[at] : 0.0f;
        return;
    }
    *l = in_at(i, first);
    *r = stereo ? in_at(i, first + 1) : *l;
}

static void rec_push_audio(RecSlot *r, unsigned a, unsigned b)   /* frames [a, b) of the sub-block, after the skip */
{
    if (b <= a) return;
    unsigned cnt = b - a;
    unsigned drop = r->skip < cnt ? r->skip : cnt;
    r->skip -= drop;
    a += drop;
    if (b <= a) return;
    unsigned w = atomic_load_explicit(&r->rw, memory_order_relaxed), rd = atomic_load_explicit(&r->rr, memory_order_acquire);
    for (unsigned i = a; i < b; ++i) {
        if (w - rd >= REC_RING_FRAMES) { atomic_store(&r->overflow, true); break; }
        float l, rr;
        chan_in(r->ch, r->in_first, r->in_count > 1, i, &l, &rr);
        size_t at = (size_t)(w % REC_RING_FRAMES) * 2;
        r->ring[at] = l; r->ring[at + 1] = rr;
        ++w;
    }
    atomic_fetch_add_explicit(&r->frames, (unsigned long long)(w - atomic_load_explicit(&r->rw, memory_order_relaxed)), memory_order_relaxed);
    atomic_store_explicit(&r->rw, w, memory_order_release);
}

static void rec_process(Session *s, unsigned n)
{
    if (atomic_load_explicit(&s->rec_active, memory_order_acquire) <= 0) return;
    float T = atomic_load(&s->tempo);
    if (!(T > 0.0f)) T = 120.0f;
    double fpb = 60.0 * (double)(s->sample_rate > 0 ? s->sample_rate : 48000) / (double)T;
    bool running = atomic_load(&s->tp_running) && !atomic_load(&s->tp_reset);
    double tp = running ? atomic_load(&s->tp_beats) : 0.0;
    for (int i = 0; i < MAX_REC; ++i) {
        RecSlot *r = &s->rec[i];
        int st = atomic_load_explicit(&r->state, memory_order_acquire);
        if (st == REC_DONE) { atomic_fetch_add(&r->after, n); continue; }   /* the UI will start the clip in time */
        if (st < REC_WAIT || st > REC_STOPPING) continue;
        if (r->ch < 0 || r->ch >= s->channel_count) continue;
        unsigned f0 = 0;
        if (st == REC_WAIT) {
            double sb = atomic_load(&r->start_beat);
            if (sb < 0.0 || !running) { f0 = 0; r->beat0 = tp; }
            else {
                double fu = floor((sb - tp) * fpb + 0.5);
                if (fu >= (double)n) continue;           /* not yet */
                f0 = fu > 0.0 ? (unsigned)fu : 0;
                r->beat0 = sb;
            }
            r->skip = r->latency;
            r->tail = 0;
            r->stopped_at = false;
            atomic_store(&r->state, REC_ON);
            st = REC_ON;
        }
        /* where it ends in this block */
        unsigned fs = n;
        bool stop_now = false;
        if (st == REC_STOPPING && !r->stopped_at) {
            double eb = atomic_load(&r->stop_beat);
            if (eb < 0.0) { fs = f0; stop_now = true; }
            else {
                double fu = floor((eb - tp) * fpb + 0.5);
                if (fu < (double)n) { fs = fu > (double)f0 ? (unsigned)fu : f0; stop_now = true; }
            }
            if (stop_now) {
                double end_beat = eb >= 0.0 ? eb : tp + (double)fs / fpb;
                double len = end_beat - r->beat0;
                if (len < 1.0 / 64.0) len = 1.0 / 64.0;
                atomic_store(&r->final_beats, len);
                r->stopped_at = true;
                r->tail = r->latency;
            }
        }
        if (!r->stopped_at || stop_now)
            atomic_store_explicit(&r->rec_beats, tp + (double)(stop_now ? fs : n) / fpb - r->beat0, memory_order_relaxed);
        if (r->midi) {
            /* the messages the keyboard sent to this channel in this block (they are in its list, frame order) */
            int c = r->ch;
            for (int k = 0; k < s_chn[c]; ++k) {
                const QMidiEv *e = &s_chev[c][k];
                if (e->frame < f0 || (r->stopped_at && e->frame >= fs)) continue;
                unsigned stt = e->d[0] & 0xF0;
                if (stt != 0x80 && stt != 0x90) continue;
                unsigned w = atomic_load_explicit(&r->mw, memory_order_relaxed);
                if (w - atomic_load_explicit(&r->mr, memory_order_acquire) >= REC_MEV) break;
                RecEv *ev = &r->mev[w % REC_MEV];
                ev->beat = tp + (double)e->frame / fpb - r->beat0;
                memcpy(ev->m, e->d, 3);
                atomic_store_explicit(&r->mw, w + 1, memory_order_release);
            }
            if (r->stopped_at) {                         /* the clip plays on from the stop, in time */
                Clip *cl = &s->channels[c].clips[r->sc];
                if (atomic_load(&cl->has_clip) && atomic_load(&cl->is_midi)) {
                    cl->start_offset = fs < n ? fs : n - 1;
                    atomic_fetch_add(&cl->m_gen, 1);
                    atomic_store(&cl->ended, false);
                    atomic_store(&cl->playing, true); atomic_store(&cl->tr_out, false);
                }
                atomic_store(&r->after, (unsigned long long)(n - fs));
                atomic_store(&r->state, REC_DONE);
            }
            continue;
        }
        /* audio */
        if (!r->ring) continue;
        if (!r->stopped_at) { rec_push_audio(r, f0, n); continue; }
        unsigned a = stop_now ? f0 : 0, b = stop_now ? fs : 0;
        rec_push_audio(r, a, b);                          /* until the stop... */
        unsigned from = stop_now ? fs : 0;
        unsigned k = n - from < r->tail ? n - from : r->tail;
        rec_push_audio(r, from, from + k);                /* ...and the delay of the card after it */
        r->tail -= k;
        atomic_fetch_add(&r->after, (unsigned long long)(n - from));
        if (r->tail == 0) atomic_store(&r->state, REC_DONE);
    }
}

static void render_sub(Session *s, float *out, unsigned n, int out_ch,
                       bool any_solo, float *master_peak, float *mpk_l, float *mpk_r,
                       float *const *gouts, int ngo, size_t goff)
{
    queue_launch(s, n);
    midi_route(s);                                      /* 1.2 */
    ql_process(s, n);                                   /* 1.1 */
    rec_process(s, n);                                  /* 1.4: before the beat moves on */
    transport_advance(s, n);                            /* 1.1: tp_beats = the end of this block */

    memset(s_mixL, 0, n * sizeof(float));
    memset(s_mixR, 0, n * sizeof(float));
    s_hw_used = 0;

    for (int c = 0; c < s->channel_count; ++c) {
        Channel *ch = &s->channels[c];

        /* which clips of the channel are playing */
        int idx[MAX_SCENES];
        bool tail_only[MAX_SCENES];
        int na = 0;
        for (int sc = 0; sc < s->scene_count; ++sc) {
            Clip *cl = &ch->clips[sc];
            if (cl->m_live || (atomic_load(&cl->is_midi) && atomic_load(&cl->has_clip))) {   /* 1.3: a MIDI clip -> notes */
                mclip_block(s, c, cl, n);
                continue;
            }
            if (!atomic_load(&cl->has_clip) || atomic_load(&cl->is_note) || !cl->stream) {
                cl->dc_was_playing = false; cl->dc_tail = 0;
                continue;
            }
            bool pl = atomic_load(&cl->playing);
            if (!pl) {
                /* just stopped (stop/pause/another clip in the channel): the old audio fades out smoothly over ~2.7 ms instead of abruptly */
                if (cl->dc_was_playing) { cl->dc_was_playing = false; cl->dc_tail = DC_TAIL; }
                cl->wsw_wait = false; cl->wsw_blocks = 0;
                atomic_store(&cl->xf_vis_on, false);
                if (cl->dc_tail == 0) continue;
            }
            tail_only[na] = !pl;
            idx[na++] = sc;
        }

        /* channel with plugins (step 34): the clips -> sum -> the plugins -> volume/pan.
         * The plugins also run when there is no clip (echo/reverb tails). Without plugins - the old path, as before. */
        FxChain *fxc = atomic_load_explicit(&ch->fxchain, memory_order_acquire);
        bool plug = fxc && fxc->nactive > 0;
        bool mon = (s_in || s_gin) && atomic_load_explicit(&ch->armed, memory_order_relaxed) && atomic_load_explicit(&ch->monitor, memory_order_relaxed);
        bool fxm = plug || mon;                         /* 1.4: the input is heard through the channel (and its plugins) */

        /* 2.1: an armed channel's meter shows what comes into the input (the microphone's level), also without
         * monitoring (with monitoring it goes through the channel and is metered there anyway) */
        if ((s_in || s_gin) && !mon && atomic_load_explicit(&ch->armed, memory_order_relaxed)) {   /* (2.2: also graph inputs) */
            bool inst = false;
            if (plug) for (int k = 0; k < fxc->n; ++k) if (!fxc->byp[k] && qplug_wants_midi(fxc->p[k])) inst = true;
            if (!inst) {
                int f = atomic_load_explicit(&ch->rec_in_first, memory_order_relaxed);
                bool st2 = atomic_load_explicit(&ch->rec_in_stereo, memory_order_relaxed);
                for (unsigned i = 0; i < n; ++i) {
                    float l, r;
                    chan_in(c, f, st2, i, &l, &r);
                    float al = fa(l), ar = fa(r);
                    if (al > s_chpk_l[c]) s_chpk_l[c] = al;
                    if (ar > s_chpk_r[c]) s_chpk_r[c] = ar;
                    float a = al > ar ? al : ar;
                    if (a > s_chpeak[c]) s_chpeak[c] = a;
                }
            }
        }

        if (na == 0 && !fxm) {
            ch->sur_init = false;                       /* 1.4.19: the next sound starts with the right gains */
            atomic_store_explicit(&ch->sur_vis_on, false, memory_order_relaxed);
            /* silent channel: do not spend CPU; the knobs simply "jump" to the target */
            atomic_store(&ch->smooth_gain, atomic_load(&ch->gain));
            atomic_store(&ch->smooth_pan,  atomic_load(&ch->pan));
            continue;
        }

        fill_gain_pan(ch, n);
        bool ch_clip = false;                         /* step 36c: above 0 dBFS in this block */

        bool muted  = atomic_load(&ch->muted);
        bool soloed = atomic_load(&ch->soloed);
        bool audible = !muted && !(any_solo && !soloed);

        RouteMask rl = atomic_load(&ch->route_l), rr = atomic_load(&ch->route_r);
        SurSetup *sur = gouts ? NULL : atomic_load_explicit(&ch->sur, memory_order_acquire);   /* 1.4.19 */
        if (sur && sur->n <= 0) sur = NULL;
        const SurAuto *sur_a = NULL;
        float sur_t = 0.0f;
        if (sur)                                        /* the clip that plays leads the movement */
            for (int k = 0; k < na; ++k) {
                if (tail_only[k]) continue;
                Clip *cl = &ch->clips[idx[k]];
                sur_a = atomic_load_explicit(&cl->sur_auto, memory_order_acquire);
                sur_t = (float)((double)atomic_load(&cl->position) / (double)(s->sample_rate > 0 ? s->sample_rate : 48000));
                break;
            }
        bool custom = gouts || sur || !(rl == ROUTE_DEFAULT_L && rr == ROUTE_DEFAULT_R);
        if (custom) { memset(s_cl, 0, n * sizeof(float)); memset(s_cr, 0, n * sizeof(float)); }
        if (fxm) { memset(s_fxl, 0, n * sizeof(float)); memset(s_fxr, 0, n * sizeof(float)); }

        for (int k = 0; k < na; ++k) {
            Clip *cl = &ch->clips[idx[k]];
            size_t got;
            bool tail_alone = tail_only[k];
            if (stream_channels(cl->stream) > 2) {          /* 1.4.24: a multichannel clip */
                if (mc_block(s, cl, c, n, tail_alone, audible, gouts != NULL, &ch_clip, s_cl, s_cr)) {
                    cl->dc_was_playing = false;
                    cl->dc_tail = 0;
                    size_t sm = atomic_load(&cl->start_marker);
                    size_t cl_len = __atomic_load_n(&cl->wav.frame_count, __ATOMIC_RELAXED);
                    if (sm > cl_len) sm = cl_len;
                    atomic_store(&cl->ended, true);
                    atomic_store(&cl->playing, false);
                    stream_stop(cl->stream);
                    atomic_store(&cl->position, sm);
                } else if (!tail_alone) atomic_store(&cl->position, stream_position(cl->stream));
                continue;
            }
            /* warp switched on/off while playing: this block still plays the OLD path and fades it out */
            bool wnow = atomic_load_explicit(&cl->stretch_on, memory_order_acquire) && cl->stretch;
            bool wswitch = !tail_alone && cl->dc_was_playing && cl->wsw_init && wnow != cl->wsw_warp && !cl->start_offset;
            if (wswitch) {
                got = clip_read_path(cl, s_blk, n, cl->wsw_warp);
                if (got < n) memset(s_blk + got * 2, 0, (size_t)(n - got) * 2 * sizeof(float));
                for (unsigned i = 0; i < n; ++i) {
                    float g = 0.5f + 0.5f * cosf(((float)i + 0.5f) / (float)n * (float)M_PI);
                    s_blk[i * 2 + 0] *= g; s_blk[i * 2 + 1] *= g;
                }
                got = n;
                cl->dc_gen = atomic_load(&cl->stretch_gen);      /* not a "restart": no extra fade */
                cl->dc_tail = 0; cl->dc_fadein = 0;
                cl->wsw_warp = wnow;
                cl->wsw_wait = true;                               /* the new path fades in once it sounds */
                cl->wsw_fadein = WSW_FADEIN;
            }
            if (!tail_alone && !wswitch) { cl->wsw_warp = wnow; cl->wsw_init = true; }
            if (!tail_alone && !wswitch) {
                /* new start or seek (stretch_gen changed): the old audio fades out, the new one fades in */
                unsigned gen = atomic_load(&cl->stretch_gen);
                bool restarted = cl->dc_was_playing && gen != cl->dc_gen;
                if (!cl->dc_was_playing || restarted) {
                    if (restarted) cl->dc_tail = DC_TAIL;
                    cl->dc_fadein = (cl->q_launch && !restarted) ? 0 : DC_FADEIN;   /* the seamless queue - without */
                    if (restarted && wnow) {
                        /* 1.4.13: through the Stretch the new sound comes a few ms later (the background thread starts
                         * again): fade it in from its first sample, not over the silence before it */
                        cl->dc_fadein = 0;
                        cl->wsw_wait = true;
                        cl->wsw_fadein = WSW_FADEIN;
                        cl->wsw_blocks = 0;
                    }
                }
                cl->q_launch = false;
                cl->dc_gen = gen;
                cl->dc_was_playing = true;
            }
            if (wswitch) {
                /* already read above */
            } else if (tail_alone) {
                memset(s_blk, 0, (size_t)n * 2 * sizeof(float));
                got = 0;
            } else if (cl->start_offset) {               /* started by the queue in the middle of the block */
                unsigned off = cl->start_offset < n ? cl->start_offset : n;
                memset(s_blk, 0, (size_t)off * 2 * sizeof(float));
                got = off + clip_read(cl, s_blk + (size_t)off * 2, n - off);
                cl->start_offset = 0;
            } else {
                got = clip_read(cl, s_blk, n);
            }

            /* no clicks: fade-in of the new audio + fade-out of the old one (from its last value) */
            if (got < n) memset(s_blk + got * 2, 0, (size_t)(n - got) * 2 * sizeof(float));
            {   /* 1.4.9: the clip's own gain + pan (0 dB / centre = not touched at all); changes glide over the block */
                float gdb = atomic_load_explicit(&cl->cgain_db, memory_order_relaxed);
                if (gdb > CLIP_GAIN_MIN_DB) gdb += atomic_load_explicit(&cl->norm_db, memory_order_relaxed);   /* 1.4.11 */
                float cp  = atomic_load_explicit(&cl->cpan, memory_order_relaxed);
                if (gdb != 0.0f || cp != 0.0f || (cl->cg_set && (cl->cg_l != 1.0f || cl->cg_r != 1.0f))) {
                    float g = gdb <= CLIP_GAIN_MIN_DB ? 0.0f : powf(10.0f, gdb / 20.0f), ppl, ppr;
                    pan_law(cp, &ppl, &ppr);
                    float tl = g * ppl, tr = g * ppr;
                    if (!cl->cg_set) { cl->cg_l = tl; cl->cg_r = tr; cl->cg_set = true; }
                    float dl = (tl - cl->cg_l) / (float)n, dr = (tr - cl->cg_r) / (float)n;
                    float gl = cl->cg_l, gr = cl->cg_r;
                    for (unsigned i = 0; i < n; ++i) {
                        gl += dl; gr += dr;
                        s_blk[i * 2 + 0] *= gl;
                        s_blk[i * 2 + 1] *= gr;
                    }
                    cl->cg_l = tl; cl->cg_r = tr;
                } else { cl->cg_l = cl->cg_r = 1.0f; cl->cg_set = true; }
            }
            if (cl->wsw_wait && !wswitch) {
                /* after a warp switch: silence until the new path really sounds (Rubber Band needs a few ms),
                 * then a smooth fade-in from that sample on */
                unsigned i0 = 0;
                if (cl->wsw_fadein == WSW_FADEIN) {
                    while (i0 < n && fabsf(s_blk[i0 * 2]) < 1e-6f && fabsf(s_blk[i0 * 2 + 1]) < 1e-6f) ++i0;
                }
                for (unsigned i = i0; i < n && cl->wsw_fadein; ++i) {
                    float t = ((float)(WSW_FADEIN - cl->wsw_fadein) + 0.5f) / (float)WSW_FADEIN;
                    float g = 0.5f - 0.5f * cosf(t * (float)M_PI);
                    s_blk[i * 2 + 0] *= g; s_blk[i * 2 + 1] *= g;
                    cl->wsw_fadein--;
                }
                if (!cl->wsw_fadein) cl->wsw_wait = false;
                else if (i0 >= n && ++cl->wsw_blocks > 40) { cl->wsw_wait = false; cl->wsw_blocks = 0; }   /* safety */
                if (!cl->wsw_wait) cl->wsw_blocks = 0;
            }
            if (cl->dc_fadein && got > 0) {
                unsigned st = DC_FADEIN - cl->dc_fadein;
                size_t lim = got < cl->dc_fadein ? got : cl->dc_fadein;
                for (size_t i = 0; i < lim; ++i) {
                    float t = ((float)(st + i) + 0.5f) / (float)DC_FADEIN;
                    float g = 0.5f - 0.5f * cosf(t * (float)M_PI);
                    s_blk[i * 2 + 0] *= g;
                    s_blk[i * 2 + 1] *= g;
                }
                cl->dc_fadein -= (unsigned)lim;
            }
            if (cl->dc_tail) {
                unsigned st = DC_TAIL - cl->dc_tail;
                size_t lim = n < cl->dc_tail ? n : cl->dc_tail;
                for (size_t i = 0; i < lim; ++i) {
                    float t = ((float)(st + i) + 0.5f) / (float)DC_TAIL;
                    float g = 0.5f + 0.5f * cosf(t * (float)M_PI);
                    s_blk[i * 2 + 0] += cl->dc_last_l * g;
                    s_blk[i * 2 + 1] += cl->dc_last_r * g;
                }
                cl->dc_tail -= (unsigned)lim;
                if (got < lim) got = lim;
            }
            if (tail_alone) {
                for (size_t i = 0; i < got; ++i) {   /* only the fade-out of the stopped clip */
                    float l = s_blk[i * 2 + 0], r = s_blk[i * 2 + 1];
                    if (fxm) { s_fxl[i] += l; s_fxr[i] += r; continue; }
                    if (audible) {
                        if (custom) { s_cl[i] += l * s_rg[i] * s_pl[i]; s_cr[i] += r * s_rg[i] * s_pr[i]; }
                        else        { s_mixL[i] += l * s_rg[i] * s_pl[i]; s_mixR[i] += r * s_rg[i] * s_pr[i]; }
                    }
                }
                continue;
            }

            /* crossfade: smooth fade-in/fade-out, sample by sample (sin/cos = equal power, no "dip") */
            bool fade_done = false;
            int xdir = atomic_load(&cl->xf_dir);
            if (xdir && atomic_load(&cl->stretch_gen) != cl->xf_gen) {      /* manually restarted/skipped */
                atomic_store(&cl->xf_dir, 0);
                xdir = 0;
            }
            if (xdir) {
                double inv = 1.0 / (double)cl->xf_len;
                for (size_t i = 0; i < got; ++i) {
                    long p = cl->xf_pos + (long)i;
                    float g;
                    if (p <= 0)                g = xdir > 0 ? 0.0f : 1.0f;
                    else if (p >= cl->xf_len)  g = xdir > 0 ? 1.0f : 0.0f;
                    else {
                        float t = (float)((double)p * inv) * (float)(M_PI * 0.5);
                        g = xdir > 0 ? sinf(t) : cosf(t);
                    }
                    s_blk[i * 2 + 0] *= g;
                    s_blk[i * 2 + 1] *= g;
                }
                cl->xf_pos += (long)n;
                if (cl->xf_pos >= cl->xf_len) {
                    atomic_store(&cl->xf_dir, 0);
                    if (xdir < 0) fade_done = true;            /* fully faded out -> stops (the silence after it is not needed) */
                }
                /* for the ghost fader: the gain at the end of this block, only while the fade really moves */
                long pe = cl->xf_pos;
                if (pe > 0 && pe < cl->xf_len) {
                    float t = (float)((double)pe / (double)cl->xf_len) * (float)(M_PI * 0.5);
                    atomic_store(&cl->xf_vis, xdir > 0 ? sinf(t) : cosf(t));
                    atomic_store(&cl->xf_vis_on, true);
                } else atomic_store(&cl->xf_vis_on, false);
            } else if (atomic_load_explicit(&cl->xf_vis_on, memory_order_relaxed)) {
                atomic_store(&cl->xf_vis_on, false);
            }

            /* 1.4.17: a scene transition: the clip's own ramp (equal power); "Stop automations" holds it where it is */
            {
                long rq = atomic_exchange_explicit(&cl->tr_req_len, 0, memory_order_acq_rel);
                if (rq < 0) { cl->tr_on = false; cl->tr_g = 1.0f; }
                else if (rq > 0) {
                    float from = atomic_load(&cl->tr_req_from), to = atomic_load(&cl->tr_req_to);
                    if (from >= 0.0f) cl->tr_g = from;
                    else if (!cl->tr_on) cl->tr_g = 1.0f;
                    cl->tr_to = to;
                    cl->tr_step = (to - cl->tr_g) / (float)rq;
                    cl->tr_on = true;
                }
                if (cl->tr_on) {
                    bool hold = atomic_load_explicit(&s->auto_hold, memory_order_relaxed);
                    float g = cl->tr_g, st = cl->tr_step, to = cl->tr_to;
                    for (unsigned i = 0; i < n; ++i) {
                        if (!hold) {
                            g += st;
                            if ((st >= 0.0f && g >= to) || (st < 0.0f && g <= to)) g = to;
                        }
                        float e = sinf(g * (float)(M_PI * 0.5));
                        s_blk[i * 2 + 0] *= e;
                        s_blk[i * 2 + 1] *= e;
                    }
                    cl->tr_g = g;
                    bool moving = g != to;
                    atomic_store(&cl->xf_vis, sinf(g * (float)(M_PI * 0.5)));       /* the "ghost" fader shows it */
                    atomic_store(&cl->xf_vis_on, moving || hold);
                    if (!moving && !hold) {
                        cl->tr_on = false;
                        atomic_store(&cl->xf_vis_on, false);
                        if (g <= 0.0f) fade_done = true;      /* faded out -> stops */
                    }
                }
            }

            for (size_t i = 0; i < got; ++i) {
                float l = s_blk[i * 2 + 0];
                float r = s_blk[i * 2 + 1];
                if (fxm) { s_fxl[i] += l; s_fxr[i] += r; continue; }
                if (audible) {
                    if (custom) {
                        s_cl[i] += l * s_rg[i] * s_pl[i];
                        s_cr[i] += r * s_rg[i] * s_pr[i];
                    } else {
                        s_mixL[i] += l * s_rg[i] * s_pl[i];
                        s_mixR[i] += r * s_rg[i] * s_pr[i];
                    }
                }
                float al = fa(l), ar = fa(r);
                float a = (al > ar ? al : ar) * s_rg[i];
                if (a > s_chpeak[c]) s_chpeak[c] = a;
                float pl = al * s_rg[i] * s_pl[i] * PAN_COMP, pr = ar * s_rg[i] * s_pr[i] * PAN_COMP;
                if (pl > s_chpk_l[c]) s_chpk_l[c] = pl;
                if (pr > s_chpk_r[c]) s_chpk_r[c] = pr;
                if (pl > 1.0f || pr > 1.0f) ch_clip = true;
            }

            if (got > 0) { cl->dc_last_l = s_blk[(got - 1) * 2 + 0]; cl->dc_last_r = s_blk[(got - 1) * 2 + 1]; }
            if (fade_done || clip_finished(cl)) {
                cl->dc_was_playing = false;           /* ended by itself (it is already silent) -> no fade-out */
                cl->dc_tail = 0;
                size_t sm = atomic_load(&cl->start_marker);
                size_t cl_len = __atomic_load_n(&cl->wav.frame_count, __ATOMIC_RELAXED);
                if (sm > cl_len) sm = cl_len;
                atomic_store(&cl->ended, true);       /* ended by itself (for the queue) */
                atomic_store(&cl->playing, false);
                stream_stop(cl->stream);
                if (cl->stretch) stretch_release(cl->stretch);
                cl->stretch_live = false;
                atomic_store(&cl->position, sm);
            } else {
                atomic_store(&cl->position, clip_heard_pos(cl));
            }
        }

        if (fxm) {
            if (mon) {                                       /* 1.4: monitoring: the input into the channel */
                int f = atomic_load_explicit(&ch->rec_in_first, memory_order_relaxed);
                bool st2 = atomic_load_explicit(&ch->rec_in_stereo, memory_order_relaxed);
                for (unsigned i = 0; i < n; ++i) {
                    float l, r;
                    chan_in(c, f, st2, i, &l, &r);
                    s_fxl[i] += l; s_fxr[i] += r;
                }
            }
            if (s_chn[c] > 1) sort_ev(s_chev[c], s_chn[c]);
            if (plug && s_chn[c] > 0)                        /* 1.2: MIDI for the instrument(s) of this channel */
                for (int k = 0; k < fxc->n; ++k) if (!fxc->byp[k] && qplug_wants_midi(fxc->p[k])) qplug_midi(fxc->p[k], s_chev[c], s_chn[c]);
            if (plug) for (int k = 0; k < fxc->n; ++k) if (!fxc->byp[k]) qplug_process(fxc->p[k], s_fxl, s_fxr, n);
            for (unsigned i = 0; i < n; ++i) {
                float l = s_fxl[i], r = s_fxr[i];
                if (audible) {
                    if (custom) { s_cl[i] += l * s_rg[i] * s_pl[i];   s_cr[i] += r * s_rg[i] * s_pr[i]; }
                    else        { s_mixL[i] += l * s_rg[i] * s_pl[i]; s_mixR[i] += r * s_rg[i] * s_pr[i]; }
                }
                float al = fa(l), ar = fa(r);
                float a = (al > ar ? al : ar) * s_rg[i];
                if (a > s_chpeak[c]) s_chpeak[c] = a;
                float pl = al * s_rg[i] * s_pl[i] * PAN_COMP, pr = ar * s_rg[i] * s_pr[i] * PAN_COMP;
                if (pl > s_chpk_l[c]) s_chpk_l[c] = pl;
                if (pr > s_chpk_r[c]) s_chpk_r[c] = pr;
                if (pl > 1.0f || pr > 1.0f) ch_clip = true;
            }
        }

        if (ch_clip && audible) atomic_store(&ch->clipped, true);
        if (gouts) {
            if (2 * c + 1 < ngo) {
                if (gouts[2 * c])     memcpy(gouts[2 * c] + goff, s_cl, n * sizeof(float));
                if (gouts[2 * c + 1]) memcpy(gouts[2 * c + 1] + goff, s_cr, n * sizeof(float));
            }
        } else if (sur) {
            if (audible) sur_out(ch, sur, sur_a, sur_t, s_cl, s_cr, n);
        } else if (custom) {
            route_mask_add(rl, s_cl, n);
            route_mask_add(rr, s_cr, n);
        }
    }
    if (gouts) return;          /* the master is a separate node in the graph */

    /* master */
    RouteMask ml = atomic_load(&s->master_route_l), mr = atomic_load(&s->master_route_r);
    bool simple = (ml == MASTER_ROUTE_DEFAULT_L && mr == MASTER_ROUTE_DEFAULT_R && s_hw_used == 0);
    master_block(s, s_mixL, s_mixR, s_cl, s_cr, n, master_peak, mpk_l, mpk_r);   /* s_cl/s_cr: the master after the volume */
    if (s_cap_n) capture_push_outputs(s, n, simple, ml, mr);   /* 1.4.23 (before the master is added to the outputs) */
    if (simple) {
        for (unsigned i = 0; i < n; ++i) {
            out[(size_t)i * out_ch + 0] = clip1(s_cl[i]);
            out[(size_t)i * out_ch + 1] = clip1(s_cr[i]);
        }
    }

    if (!simple) {
        route_mask_add(ml << 2, s_cl, n);       /* master L -> outputs */
        route_mask_add(mr << 2, s_cr, n);
        int lim = out_ch < MAX_HW_OUT ? out_ch : MAX_HW_OUT;
        for (int k = 0; k < lim; ++k) {
            if (!(s_hw_used & RBIT(k))) continue;
            for (unsigned i = 0; i < n; ++i) {
                float v = s_hw[k][i];
                if (!(v == v)) v = 0.0f;
                v = v >  1.0f ?  1.0f : (v < -1.0f ? -1.0f : v);
                out[(size_t)i * out_ch + k] = v;
            }
        }
    }
}

static void render_impl(Session *s, float *out, unsigned long frame_count, int out_ch);
void mixer_render(Session *s, float *out, unsigned long frame_count, int out_ch)
{
    render_impl(s, out, frame_count, out_ch);
    s_in = NULL;                                     /* 1.4: the input is for one call only */
}
static void render_impl(Session *s, float *out, unsigned long frame_count, int out_ch)
{
    if (out_ch < 2) out_ch = 2;
    memset(out, 0, frame_count * (unsigned long)out_ch * sizeof(float));
    if (!s) return;
    /* the UI is moving clips in memory (inserting/deleting a channel/scene) -> this block is silence, without waiting */
    if (pthread_mutex_trylock(&s->mix_mu) != 0) {
        atomic_fetch_add(&s->audio_cycles, 1);
        return;
    }

    if (s->channel_count >= 0 && s->channel_count <= MAX_CHANNELS &&
        s->scene_count   >= 0 && s->scene_count   <= MAX_SCENES) {

        bool any_solo = false;
        for (int c = 0; c < s->channel_count; ++c)
            if (atomic_load(&s->channels[c].soloed)) { any_solo = true; break; }

        for (int c = 0; c < s->channel_count; ++c) s_chpeak[c] = s_chpk_l[c] = s_chpk_r[c] = 0.0f;
        float master_peak = 0.0f, mpk_l = 0.0f, mpk_r = 0.0f;

        unsigned long done = 0;
        while (done < frame_count) {
            unsigned n = (unsigned)(frame_count - done);
            if (n > MAX_BLOCK) n = MAX_BLOCK;
            s_in_off = (unsigned)done;                       /* 1.4: the input of this sub-block */
            render_sub(s, out + done * (unsigned long)out_ch, n, out_ch,
                       any_solo, &master_peak, &mpk_l, &mpk_r, NULL, 0, 0);
            done += n;
        }

        for (int c = 0; c < s->channel_count; ++c) {
            float old = atomic_load(&s->channels[c].peak_level);
            float nv  = s_chpeak[c] > old * PEAK_DECAY ? s_chpeak[c] : old * PEAK_DECAY;
            atomic_store(&s->channels[c].peak_level, nv);
        }
        #define DECAY_STORE(atom, val) do { float o_ = atomic_load(&(atom)); \
            atomic_store(&(atom), (val) > o_ * PEAK_DECAY ? (val) : o_ * PEAK_DECAY); } while (0)
        for (int c = 0; c < s->channel_count; ++c) {
            DECAY_STORE(s->channels[c].peak_l, s_chpk_l[c]);
            DECAY_STORE(s->channels[c].peak_r, s_chpk_r[c]);
        }
        DECAY_STORE(s->master_peak_l, mpk_l);
        DECAY_STORE(s->master_peak_r, mpk_r);
        #undef DECAY_STORE
        float old_m = atomic_load(&s->master_peak_level);
        float new_m = master_peak > old_m * PEAK_DECAY ? master_peak : old_m * PEAK_DECAY;
        atomic_store(&s->master_peak_level, new_m);
    }

    pthread_mutex_unlock(&s->mix_mu);
    /* signal to the UI thread that one full callback has passed (see audio_barrier in session.c) */
    atomic_fetch_add(&s->audio_cycles, 1);
}

/* ===================== Graph mode (PipeWire, step 28) ===================== */

static void decay_store(_Atomic float *atom, float val)
{
    float o = atomic_load(atom);
    atomic_store(atom, val > o * PEAK_DECAY ? val : o * PEAK_DECAY);
}

static void render_channels_impl(Session *s, float *const *outs, int nouts, unsigned long frame_count);
void mixer_render_channels(Session *s, float *const *outs, int nouts, unsigned long frame_count)
{
    render_channels_impl(s, outs, nouts, frame_count);
    s_in = NULL;
}
static void render_channels_impl(Session *s, float *const *outs, int nouts, unsigned long frame_count)
{
    for (int k = 0; k < nouts; ++k) if (outs[k]) memset(outs[k], 0, frame_count * sizeof(float));
    if (!s) return;
    if (pthread_mutex_trylock(&s->mix_mu) != 0) {
        atomic_fetch_add(&s->audio_cycles, 1);
        return;
    }
    if (s->channel_count >= 0 && s->channel_count <= MAX_CHANNELS &&
        s->scene_count   >= 0 && s->scene_count   <= MAX_SCENES) {
        bool any_solo = false;
        for (int c = 0; c < s->channel_count; ++c)
            if (atomic_load(&s->channels[c].soloed)) { any_solo = true; break; }
        for (int c = 0; c < s->channel_count; ++c) s_chpeak[c] = s_chpk_l[c] = s_chpk_r[c] = 0.0f;
        float dummy_m = 0, dummy_l = 0, dummy_r = 0;
        unsigned long done = 0;
        while (done < frame_count) {
            unsigned n = (unsigned)(frame_count - done);
            if (n > MAX_BLOCK) n = MAX_BLOCK;
            s_in_off = (unsigned)done;
            render_sub(s, NULL, n, 2, any_solo, &dummy_m, &dummy_l, &dummy_r, outs, nouts, done);
            done += n;
        }
        for (int c = 0; c < s->channel_count; ++c) {
            decay_store(&s->channels[c].peak_level, s_chpeak[c]);
            decay_store(&s->channels[c].peak_l, s_chpk_l[c]);
            decay_store(&s->channels[c].peak_r, s_chpk_r[c]);
        }
    }
    pthread_mutex_unlock(&s->mix_mu);
    atomic_fetch_add(&s->audio_cycles, 1);
}

static float s_zero[MAX_BLOCK];
static float s_gl[MAX_BLOCK], s_gr[MAX_BLOCK];

void mixer_render_master(Session *s, const float *in_l, const float *in_r, float *out_l, float *out_r,
                         unsigned long frame_count)
{
    if (!s) {
        if (out_l) memset(out_l, 0, frame_count * sizeof(float));
        if (out_r) memset(out_r, 0, frame_count * sizeof(float));
        return;
    }
    float master_peak = 0.0f, mpk_l = 0.0f, mpk_r = 0.0f;
    unsigned long done = 0;
    while (done < frame_count) {
        unsigned n = (unsigned)(frame_count - done);
        if (n > MAX_BLOCK) n = MAX_BLOCK;
        {   /* 1.3.1: the metronome needs the beat at the end of THIS part (tp_beats = the end of the whole cycle) */
            float T = atomic_load(&s->tempo);
            if (!(T > 0.0f)) T = 120.0f;
            double bpf = (double)T / (60.0 * (double)(s->sample_rate > 0 ? s->sample_rate : 48000));
            s_met_end = atomic_load(&s->tp_beats) - (double)(frame_count - done - n) * bpf;
            if (s_met_end < 0.0) s_met_end = 0.0;
        }
        master_block(s, in_l ? in_l + done : s_zero, in_r ? in_r + done : s_zero, s_gl, s_gr, n,
                     &master_peak, &mpk_l, &mpk_r);
        s_met_end = -1.0;
        for (unsigned i = 0; i < n; ++i) {
            if (out_l) out_l[done + i] = clip1(s_gl[i]);
            if (out_r) out_r[done + i] = clip1(s_gr[i]);
        }
        done += n;
    }
    decay_store(&s->master_peak_l, mpk_l);
    decay_store(&s->master_peak_r, mpk_r);
    decay_store(&s->master_peak_level, master_peak);
}
