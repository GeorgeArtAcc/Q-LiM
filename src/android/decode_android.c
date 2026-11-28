/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: what ffmpeg does on a computer - files libsndfile cannot read (M4A/AAC, WMA where the phone can, MP3 if
 * libsndfile's own decoder fails, ...) are decoded with Android's own decoders (NDK MediaExtractor + MediaCodec) into
 * a 32-bit float WAV in Q-LiM's cache. Called by wav.c (ffmpeg_decode). */
#include "decode_android.h"
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <sndfile.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PCM_16    2           /* AudioFormat.ENCODING_PCM_16BIT */
#define PCM_FLOAT 4           /* AudioFormat.ENCODING_PCM_FLOAT */

int android_decode_to_wav(const char *path, const char *out_wav, int keep_channels)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 1;
    struct stat st;
    if (fstat(fd, &st) != 0) { close(fd); return 1; }
    AMediaExtractor *ex = AMediaExtractor_new();
    AMediaCodec *codec = NULL;
    AMediaFormat *fmt = NULL;
    SNDFILE *sf = NULL;
    float *conv = NULL;
    size_t conv_cap = 0;
    int rc = 1;
    if (!ex || AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size) != AMEDIA_OK) goto done;

    /* the first audio track */
    const char *mime = NULL;
    size_t nt = AMediaExtractor_getTrackCount(ex);
    for (size_t i = 0; i < nt; ++i) {
        AMediaFormat *f = AMediaExtractor_getTrackFormat(ex, i);
        const char *m = NULL;
        if (f && AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && m && !strncmp(m, "audio/", 6)) {
            AMediaExtractor_selectTrack(ex, i);
            fmt = f;
            mime = m;
            break;
        }
        if (f) AMediaFormat_delete(f);
    }
    if (!fmt || !mime) goto done;
    int32_t sr = 0, ch = 0, enc = PCM_16;
    AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, &sr);
    AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &ch);
    codec = AMediaCodec_createDecoderByType(mime);
    if (!codec) goto done;
    AMediaFormat_setInt32(fmt, "pcm-encoding", PCM_FLOAT);        /* float when the decoder can (Android 9+) */
    if (AMediaCodec_configure(codec, fmt, NULL, NULL, 0) != AMEDIA_OK) goto done;
    if (AMediaCodec_start(codec) != AMEDIA_OK) goto done;

    int in_eos = 0, idle = 0;
    int out_ch = 0;
    for (;;) {
        if (!in_eos) {
            ssize_t ii = AMediaCodec_dequeueInputBuffer(codec, 5000);
            if (ii >= 0) {
                size_t cap = 0;
                uint8_t *buf = AMediaCodec_getInputBuffer(codec, (size_t)ii, &cap);
                ssize_t n = buf ? AMediaExtractor_readSampleData(ex, buf, cap) : -1;
                if (n < 0) {
                    AMediaCodec_queueInputBuffer(codec, (size_t)ii, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    in_eos = 1;
                } else {
                    int64_t t = AMediaExtractor_getSampleTime(ex);
                    AMediaCodec_queueInputBuffer(codec, (size_t)ii, 0, (size_t)n, (uint64_t)(t < 0 ? 0 : t), 0);
                    AMediaExtractor_advance(ex);
                }
            }
        }
        AMediaCodecBufferInfo info;
        ssize_t oi = AMediaCodec_dequeueOutputBuffer(codec, &info, 5000);
        if (oi >= 0) {
            idle = 0;
            if (info.size > 0 && ch > 0 && sr > 0) {
                if (!sf) {                                    /* the WAV, once the decoder said what comes out */
                    out_ch = keep_channels ? ch : 2;
                    SF_INFO si;
                    memset(&si, 0, sizeof si);
                    si.samplerate = sr; si.channels = out_ch; si.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
                    sf = sf_open(out_wav, SFM_WRITE, &si);
                    if (!sf) { AMediaCodec_releaseOutputBuffer(codec, (size_t)oi, false); goto done; }
                }
                size_t osz = 0;
                uint8_t *ob = AMediaCodec_getOutputBuffer(codec, (size_t)oi, &osz);
                if (ob) {
                    const uint8_t *d = ob + info.offset;
                    int bps = enc == PCM_FLOAT ? 4 : 2;
                    size_t frames = (size_t)info.size / (size_t)(bps * ch);
                    size_t need = frames * (size_t)out_ch;
                    if (need > conv_cap) {
                        float *nb = realloc(conv, need * sizeof(float));
                        if (!nb) { AMediaCodec_releaseOutputBuffer(codec, (size_t)oi, false); goto done; }
                        conv = nb; conv_cap = need;
                    }
                    for (size_t f = 0; f < frames; ++f)
                        for (int c = 0; c < out_ch; ++c) {
                            int src = c < ch ? c : ch - 1;                 /* mono -> both sides */
                            size_t k = f * (size_t)ch + (size_t)src;
                            float v;
                            if (enc == PCM_FLOAT) memcpy(&v, d + k * 4, 4);
                            else { int16_t s16; memcpy(&s16, d + k * 2, 2); v = (float)s16 / 32768.0f; }
                            conv[f * (size_t)out_ch + (size_t)c] = v;
                        }
                    sf_writef_float(sf, conv, (sf_count_t)frames);
                }
            }
            AMediaCodec_releaseOutputBuffer(codec, (size_t)oi, false);
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) { rc = sf ? 0 : 1; break; }
        } else if (oi == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat *of = AMediaCodec_getOutputFormat(codec);
            if (of) {
                int32_t v;
                if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_SAMPLE_RATE, &v) && v > 0 && !sf) sr = v;
                if (AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &v) && v > 0 && !sf) ch = v;
                if (AMediaFormat_getInt32(of, "pcm-encoding", &v)) enc = v == PCM_FLOAT ? PCM_FLOAT : PCM_16;
                else enc = PCM_16;
                AMediaFormat_delete(of);
            }
        } else if (oi == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            if (in_eos && ++idle > 400) { rc = sf ? 0 : 1; break; }     /* ~2 s with nothing more: done */
        }
    }

done:
    if (sf) sf_close(sf);
    if (rc != 0) unlink(out_wav);
    free(conv);
    if (codec) { AMediaCodec_stop(codec); AMediaCodec_delete(codec); }
    if (fmt) AMediaFormat_delete(fmt);
    if (ex) AMediaExtractor_delete(ex);
    close(fd);
    return rc;
}
