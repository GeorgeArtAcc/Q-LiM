/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* 2.2: tempo automation (the master line + a clip's own line), linked copies of clips, the channels' own inputs
 * (PipeWire graph mode: In L/R per channel) - through the real session, mixer, project and undo code. */
#define _POSIX_C_SOURCE 200809L
#include "../src/session.h"
#include "../src/mixer.h"
#include "../src/project.h"
#include "../src/undo.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fails++; } else { printf("ok: "); printf(__VA_ARGS__); printf("\n"); } } while (0)
static void nap(long us) { struct timespec t = { us / 1000000, (us % 1000000) * 1000 }; nanosleep(&t, NULL); }

static void render(Session *s, double secs)
{
    float buf[256 * 2];
    size_t n = (size_t)(secs * s->sample_rate);
    for (size_t d = 0; d < n; d += 256) { mixer_render(s, buf, 256, 2); nap((long)(1e6 * 256 / s->sample_rate)); }
}

int main(int argc, char **argv)
{
    const char *drums = argc > 1 ? argv[1] : "t_128_house.wav";
    const char *tone  = argc > 2 ? argv[2] : "tone.wav";
    static Session S;
    Session *s = &S;
    session_init(s, 48000);
    streams_init();
    for (int i = 0; i < 3; ++i) session_add_channel(s, NULL);
    for (int i = 0; i < 4; ++i) session_add_scene(s);
    atomic_store(&s->audio_running, false);

    /* 1) the line itself */
    TPt p[3] = { { 8.0, 140.0f }, { 0.0, 100.0f }, { 4.0, 120.0f } };
    tauto_sort(p, 3);
    CHECK(p[0].x == 0.0 && p[2].x == 8.0, "points sorted by x");
    TempoAuto *a = malloc(sizeof *a + 3 * sizeof(TPt)); a->n = 3; memcpy(a->p, p, sizeof p);
    CHECK(tauto_at(a, -5) == 100.0f && tauto_at(a, 2) == 110.0f && tauto_at(a, 6) == 130.0f && tauto_at(a, 99) == 140.0f,
          "values: before / between / after (100, 110, 130, 140)");
    free(a);
    char txt[256]; TPt q[8];
    tauto_to_text(p, 3, txt, sizeof txt);
    int nq = tauto_from_text(txt, q, 8);
    CHECK(nq == 3 && q[1].x == 4.0 && fabsf(q[2].bpm - 140.0f) < 0.001f, "text round trip (%s)", txt);
    CHECK(tauto_from_text("1:120 junk 3:-5 2:130", q, 8) == 1, "broken text stops cleanly");

    /* 2) the master line drives the tempo while clips play */
    CHECK(session_set_clip(s, 0, 0, drums) == 0 && session_set_clip(s, 1, 0, tone) == 0, "clips loaded");
    for (int i = 0; i < 300 && (session_clip_bpm_busy(s, 0, 0) || session_clip_bpm_busy(s, 1, 0)); ++i) { session_poll_bpm(s); nap(20000); }
    TPt m[2] = { { 0.0, 100.0f }, { 8.0, 140.0f } };
    session_set_tempo_auto(s, m, 2);
    session_set_tempo_auto_on(s, true);
    session_set_quantize(s, 0.0f);
    session_toggle_clip(s, 0, 0);
    nap(100000);
    render(s, 0.05);
    CHECK(fabsf(session_get_tempo(s) - 100.0f) < 0.6f, "at the start: %.2f BPM (want 100)", session_get_tempo(s));
    render(s, 2.2);                                   /* ~4 beats at 100..120 */
    double b = 0; session_transport(s, &b);
    float want = 100.0f + 40.0f * (float)(b / 8.0);
    CHECK(b > 3.0 && fabsf(session_get_tempo(s) - want) < 1.0f, "after %.2f beats: %.2f BPM (want ~%.2f)", b, session_get_tempo(s), want);
    session_set_tempo_auto_loop(s, 2.0);              /* repeat every 2 beats: back between 100 and 110 */
    render(s, 0.1);
    CHECK(session_get_tempo(s) <= 110.5f, "repeat every 2 beats: %.2f BPM", session_get_tempo(s));
    session_set_tempo_auto_on(s, false);
    session_set_tempo(s, 125.0f);
    render(s, 0.1);
    CHECK(fabsf(session_get_tempo(s) - 125.0f) < 0.01f, "off: the tempo stays where it is put (125)");
    session_stop_all(s);
    render(s, 0.1);

    /* 3) a clip's own line: with WARP it plays at its line instead of the master tempo */
    float orig = session_clip_bpm_orig(s, 0, 0);
    CHECK(orig > 100.0f, "the drum clip has its tempo (%.2f)", orig);
    session_set_clip_warp(s, 0, 0, true);
    TPt c[2] = { { 0.0, 100.0f }, { 48000.0 * 10, 100.0f } };
    session_clip_set_tempo_auto(s, 0, 0, c, 2);
    Clip *cl = &s->channels[0].clips[0];
    CHECK(fabs(session_clip_speed(cl) - 100.0 / orig) < 1e-3, "speed = line / own tempo (%.4f)", session_clip_speed(cl));
    CHECK(fabsf(session_clip_bpm_play(s, 0, 0) - 100.0f) < 0.01f, "plays at %.2f (the line), not the master 125", session_clip_bpm_play(s, 0, 0));
    session_toggle_clip(s, 0, 0);
    nap(100000);
    render(s, 4.0);
    size_t pos = atomic_load(&cl->position);
    double expect = 4.0 * 48000 * (100.0 / orig);
    CHECK(fabs((double)pos - expect) < 48000 * 0.15, "played %.2f s of the file in 4 s (want ~%.2f)", pos / 48000.0, expect / 48000.0);
    session_stop_all(s);
    render(s, 0.1);

    /* 4) linked copies */
    CHECK(session_set_clip(s, 2, 1, drums) == 0, "a copy of the same file");
    CHECK(session_link_clips(s, 0, 0, 2, 1) == 0, "linked");
    CHECK(session_clip_link_count(s, 2, 1) == 2 && s->channels[0].clips[0].link_id == s->channels[2].clips[1].link_id,
          "both in one group");
    CHECK(session_get_clip_warp(s, 2, 1) && session_clip_get_tempo_auto(s, 2, 1, NULL, 0) == 2, "the copy got warp + the tempo line");
    session_set_clip_gain(s, 2, 1, -6.0f);
    session_set_start_marker(s, 2, 1, 4800);
    session_link_sync(s);
    CHECK(session_get_clip_gain(s, 0, 0) == -6.0f && atomic_load(&s->channels[0].clips[0].start_marker) == 4800,
          "a change in the copy goes to the original (gain %.1f, start %zu)", session_get_clip_gain(s, 0, 0),
          atomic_load(&s->channels[0].clips[0].start_marker));
    {
        EditList *nl = edit_split(session_clip_edits(s, 0, 0), 96000);
        CHECK(nl && session_clip_apply_edits(s, 0, 0, nl, -1) == 0, "a cut in the original");
        session_link_sync(s);
        const EditList *e2 = session_clip_edits(s, 2, 1);
        CHECK(e2 && e2->n == 2, "the copy is cut too (%d parts)", e2 ? e2->n : -1);
    }
    session_link_sync(s);
    CHECK(session_get_clip_gain(s, 2, 1) == -6.0f, "nothing changes by itself");
    /* scrolling in parallel: both play, a jump in one moves the other */
    session_toggle_clip(s, 0, 0);
    session_toggle_clip(s, 2, 1);
    nap(100000);
    render(s, 0.3);
    session_play_clip_from(s, 0, 0, 480000);
    render(s, 0.2);
    size_t p0 = atomic_load(&s->channels[0].clips[0].position), p2 = atomic_load(&s->channels[2].clips[1].position);
    CHECK(p0 > 470000 && p2 > 470000 && (p0 > p2 ? p0 - p2 : p2 - p0) < 4800, "jumped together (%zu / %zu)", p0, p2);
    session_stop_all(s);
    render(s, 0.1);
    {   /* 4b) deleting one of two copies unlinks the other; undo links them again */
        undo_reset(s);
        session_clear_clip(s, 0, 0);
        session_link_sync(s);
        CHECK(s->channels[2].clips[1].link_id == 0, "the other copy is alone after a delete");
        undo_commit_now(s);
        CHECK(undo_undo(s), "undo the delete");
        session_link_sync(s);
        CHECK(s->channels[0].clips[0].link_id > 0 && s->channels[0].clips[0].link_id == s->channels[2].clips[1].link_id,
              "undo: linked again (%d / %d)", s->channels[0].clips[0].link_id, s->channels[2].clips[1].link_id);
    }

    {   /* 4c) two DIFFERENT clips in different channels, linked: time settings, start / stop / jump together */
        session_stop_all(s);
        render(s, 0.1);
        CHECK(session_set_clip(s, 1, 2, tone) == 0 && session_set_clip(s, 2, 2, drums) == 0, "two different files");
        session_set_clip_gain(s, 2, 2, -3.0f);
        session_set_start_marker(s, 1, 2, 2400);
        int lc[3] = { 1, 2, 1 }, ls[3] = { 2, 2, 3 };
        CHECK(session_link_group(s, lc, ls, 3, 0) == 2, "two in one channel: refused");
        CHECK(session_link_group(s, lc, ls, 2, 0) == 0, "linked (tone + drums)");
        CHECK(atomic_load(&s->channels[2].clips[2].start_marker) == 2400 && session_get_clip_gain(s, 2, 2) == -3.0f,
              "the marker goes over, the gain stays its own");
        session_set_clip_gain(s, 1, 2, 4.0f);
        session_set_end_marker(s, 1, 2, 96000);
        session_link_sync(s);
        CHECK(session_get_clip_gain(s, 2, 2) == -3.0f && atomic_load(&s->channels[2].clips[2].end_marker) == 96000,
              "later: the end marker follows, the gain does not");
        session_set_quantize(s, 0.0f);
        session_toggle_clip(s, 1, 2);
        CHECK(atomic_load(&s->channels[1].clips[2].playing) && atomic_load(&s->channels[2].clips[2].playing), "one launched -> both play");
        render(s, 0.3);
        session_link_sync(s);
        size_t a1 = atomic_load(&s->channels[1].clips[2].position), a2 = atomic_load(&s->channels[2].clips[2].position);
        CHECK((a1 > a2 ? a1 - a2 : a2 - a1) <= 256, "in time (%zu / %zu)", a1, a2);
        session_play_clip_from(s, 2, 2, 50000);
        render(s, 0.1);
        a1 = atomic_load(&s->channels[1].clips[2].position); a2 = atomic_load(&s->channels[2].clips[2].position);
        CHECK(a1 > 49000 && (a1 > a2 ? a1 - a2 : a2 - a1) <= 1200, "jump in one -> both (%zu / %zu)", a1, a2);
        session_stop_clip(s, 2, 2);
        session_link_sync(s);
        CHECK(!atomic_load(&s->channels[1].clips[2].playing), "one stopped -> the other stops");
        render(s, 0.1);
        session_link_sync(s);
        session_play_scene(s, 2);                       /* only channel 1 and 2 have clips in scene 3 */
        session_link_sync(s);
        CHECK(atomic_load(&s->channels[1].clips[2].playing) && atomic_load(&s->channels[2].clips[2].playing), "the scene starts both");
        session_stop_all(s);
        render(s, 0.1);
        session_link_sync(s);
        session_unlink_clip(s, 1, 2);
        CHECK(s->channels[2].clips[2].link_id == 0, "unlinked");
        session_clear_clip(s, 1, 2); session_clear_clip(s, 2, 2);
    }

    /* 5) save / load / undo */
    TPt m2[3] = { { 0.0, 90.0f }, { 16.0, 110.0f }, { 32.0, 95.5f } };
    session_set_tempo_auto(s, m2, 3);
    session_set_tempo_auto_on(s, true);
    session_set_tempo_auto_loop(s, 32.0);
    session_set_rec_input_masks(s, 1, 0x5, 0x8);           /* inputs 1+3 -> L, 4 -> R (set in Patchance) */
    const char *pp = "/tmp/qlim_link_test.limproject";
    CHECK(project_save(s, pp) == 0, "saved");
    project_new(s);
    CHECK(session_get_tempo_auto(s, NULL, 0) == 0 && !session_get_tempo_auto_on(s), "a new project has no tempo line");
    CHECK(project_load(s, pp) == 0, "loaded");
    TPt r[8];
    int nr = session_get_tempo_auto(s, r, 8);
    CHECK(nr == 3 && fabsf(r[2].bpm - 95.5f) < 0.01f && session_get_tempo_auto_on(s) && session_get_tempo_auto_loop(s) == 32.0,
          "the master line, on, repeat 32 beats - restored");
    CHECK(session_clip_get_tempo_auto(s, 0, 0, NULL, 0) == 2 && session_clip_get_tempo_auto(s, 2, 1, NULL, 0) == 2, "the clip lines restored");
    CHECK(session_clip_link_count(s, 0, 0) == 2, "the link restored");
    uint64_t il, ir;
    session_get_rec_input_masks(s, 1, &il, &ir);
    CHECK(il == 0x5 && ir == 0x8 && atomic_load(&s->channels[1].in_custom), "custom inputs restored");
    session_set_rec_input_masks(s, 2, 0x4, 0x8);
    CHECK(atomic_load(&s->channels[2].rec_in_first) == 2 && atomic_load(&s->channels[2].rec_in_stereo) && !atomic_load(&s->channels[2].in_custom),
          "inputs 3 + 4 from Patchance = \"Inputs 3 + 4 (stereo)\"");
    session_set_rec_input_masks(s, 2, 0, 0);
    CHECK(atomic_load(&s->channels[2].rec_in_first) == -1, "nothing linked = nothing from the card");

    undo_reset(s);
    TPt m3[1] = { { 0.0, 150.0f } };
    session_set_tempo_auto(s, m3, 1);
    session_clip_set_tempo_auto(s, 0, 0, NULL, 0);
    undo_commit_now(s);
    CHECK(undo_undo(s), "undo");
    nr = session_get_tempo_auto(s, r, 8);
    CHECK(nr == 3 && session_clip_get_tempo_auto(s, 0, 0, NULL, 0) == 2, "undo brings both lines back");
    CHECK(undo_redo(s) && session_get_tempo_auto(s, r, 8) == 1 && session_clip_get_tempo_auto(s, 0, 0, NULL, 0) == 0, "redo");
    session_unlink_clip(s, 2, 1);
    CHECK(session_clip_link_count(s, 0, 0) == 0 && s->channels[0].clips[0].link_id == 0, "unlinked: the other one is alone, not linked");

    /* 6) graph mode: every channel's own In L/R - monitoring and recording read them */
    {
        session_set_tempo_auto_on(s, false);
        session_stop_all(s);
        session_toggle_arm(s, 1);
        session_set_monitor(s, 1, true);
        session_route_set(s, 1, 0, ROUTE_MASTER_L); session_route_set(s, 1, 1, ROUTE_MASTER_R);
        static float inl[256], inr[256], o[6][256];
        for (int i = 0; i < 256; ++i) { inl[i] = 0.25f; inr[i] = -0.25f; }
        const float *ins[6] = { NULL, NULL, inl, inr, NULL, NULL };    /* channel 1 = ports 2, 3 */
        float *outs[6] = { o[0], o[1], o[2], o[3], o[4], o[5] };
        float pk = 0, pr = 0;
        for (int k = 0; k < 40; ++k) {
            mixer_set_channel_inputs(ins, 6, 256);
            mixer_render_channels(s, outs, 6, 256);
            mixer_set_channel_inputs(NULL, 0, 0);
        }
        for (int i = 0; i < 256; ++i) { if (o[2][i] > pk) pk = o[2][i]; if (o[3][i] < pr) pr = o[3][i]; }
        CHECK(pk > 0.1f && pr < -0.1f, "the channel hears its own In L/R (%.3f / %.3f)", pk, pr);
        float other = 0;
        for (int i = 0; i < 256; ++i) other += fabsf(o[0][i]) + fabsf(o[4][i]);
        CHECK(other == 0.0f, "the other channels hear nothing");
    }

    session_free(s);
    printf(fails ? "LINK: %d FAILED\n" : "LINK: all ok\n", fails);
    return fails ? 1 : 0;
}
