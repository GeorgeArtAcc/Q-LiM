/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
#ifndef MIDIQ_H
#define MIDIQ_H
/*
 * 1.2: MIDI for playing instruments. The MIDI keyboard (RtMidi thread) and the program itself (UI thread: the
 * computer keyboard, tests) put raw messages here; the AUDIO thread takes them at the start of every block and
 * gives them to the instrument channel that is "armed" (Session.midi_target - the selected instrument channel).
 * One lock-free queue per writer, so nothing waits.
 */
#include <stdbool.h>

enum { MIDIQ_HW = 0, MIDIQ_UI = 1, MIDIQ_N };

void midiq_push(int src, unsigned char st, unsigned char d1, unsigned char d2);   /* any thread, one per src */
/* 1.4.6: from an input only for playing: the notes are never held back by pad bindings / a waiting learn */
void midiq_push_free(int src, unsigned char st, unsigned char d1, unsigned char d2);
/* 1.3: to one channel directly (the MIDI editor's preview), not to the armed one */
void midiq_push_to(int src, int channel, unsigned char st, unsigned char d1, unsigned char d2);
/* 2.1: from a MIDI device, with its tag (midi_tag_of, 1..) so channels can listen to one device only */
void midiq_push_dev(int src, int tag, bool free_in, unsigned char st, unsigned char d1, unsigned char d2);
/* the audio thread: out[i] = status, data1, data2, channel+1 (0 = the armed channel) | 0x80 = "free",
 * device tag (0 = the program itself) */
int  midiq_pop(unsigned char (*out)[5], int max);

#endif
