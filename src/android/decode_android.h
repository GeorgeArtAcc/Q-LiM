/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: decoding with Android's own decoders (decode_android.c) - what ffmpeg does on a computer */
#ifndef QLIM_DECODE_ANDROID_H
#define QLIM_DECODE_ANDROID_H
/* path -> a 32-bit float WAV at out_wav; keep_channels = 0 makes it stereo. 0 = OK */
int android_decode_to_wav(const char *path, const char *out_wav, int keep_channels);
#endif
