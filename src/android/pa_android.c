/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: the few PortAudio calls Q-LiM makes, done with SDL's audio (AAudio on Android 8+, else OpenSL ES).
 * One "driver" and one output device (the phone's own output: speaker, headphones, USB or Bluetooth - Android
 * chooses). Step 1 of the Android version: output only, no recording (that needs the microphone permission). */
#include "portaudio.h"
#include <SDL.h>
#include <string.h>
#include <stdlib.h>

typedef struct {
    SDL_AudioDeviceID dev;
    int ch;
    PaStreamCallback *cb;
    void *user;
    PaStreamInfo info;
    int active;
} AStream;

static int g_init;
static const PaHostApiInfo g_api = { 1, paAndroidSDL, "Android", 1, paNoDevice, 0 };
static const PaDeviceInfo  g_out = { 2, "Phone audio output", 0, 0, 2, 0.010, 0.010, 0.040, 0.040, 48000.0 };

PaError Pa_Initialize(void)
{
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return paUnanticipatedHostError;
    g_init++;
    return paNoError;
}
PaError Pa_Terminate(void)
{
    if (g_init > 0) { g_init--; SDL_QuitSubSystem(SDL_INIT_AUDIO); }
    return paNoError;
}
const char *Pa_GetErrorText(PaError e)
{
    switch (e) {
    case paNoError: return "Success";
    case paInvalidDevice: return "Invalid device";
    case paInvalidChannelCount: return "Invalid number of channels";
    case paInsufficientMemory: return "Insufficient memory";
    case paBadStreamPtr: return "Invalid stream pointer";
    default: { const char *s = SDL_GetError(); return s && s[0] ? s : "Android audio error"; }
    }
}
const char *Pa_GetVersionText(void) { return "SDL audio (Android)"; }
PaHostApiIndex Pa_GetHostApiCount(void) { return 1; }
const PaHostApiInfo *Pa_GetHostApiInfo(PaHostApiIndex i) { return i == 0 ? &g_api : NULL; }
PaHostApiIndex Pa_HostApiTypeIdToHostApiIndex(PaHostApiTypeId t) { return t == paAndroidSDL ? 0 : -9979; }
PaDeviceIndex Pa_GetDeviceCount(void) { return 1; }
PaDeviceIndex Pa_GetDefaultOutputDevice(void) { return 0; }
PaDeviceIndex Pa_GetDefaultInputDevice(void) { return paNoDevice; }
const PaDeviceInfo *Pa_GetDeviceInfo(PaDeviceIndex d) { return d == 0 ? &g_out : NULL; }

static void SDLCALL sdl_cb(void *u, Uint8 *buf, int len)
{
    AStream *s = (AStream *)u;
    unsigned long frames = (unsigned long)len / (sizeof(float) * (unsigned)s->ch);
    PaStreamCallbackTimeInfo ti = { 0, 0, 0 };
    if (s->cb(NULL, buf, frames, &ti, 0, s->user) != paContinue) {
        memset(buf, 0, (size_t)len);
        s->active = 0;
    }
}

PaError Pa_OpenStream(PaStream **stream, const PaStreamParameters *in, const PaStreamParameters *out,
                      double rate, unsigned long frames, PaStreamFlags flags, PaStreamCallback *cb, void *user)
{
    (void)flags;
    if (!stream || !cb) return paNullCallback;
    *stream = NULL;
    if (in) return paInvalidDevice;                 /* no recording in step 1 */
    if (!out || out->device != 0) return paInvalidDevice;
    if (out->channelCount < 1 || out->channelCount > 2) return paInvalidChannelCount;
    if (out->sampleFormat != paFloat32) return paSampleFormatNotSupported;
    AStream *s = calloc(1, sizeof *s);
    if (!s) return paInsufficientMemory;
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = rate > 0 ? (int)(rate + 0.5) : 48000;
    want.format = AUDIO_F32SYS;
    want.channels = (Uint8)out->channelCount;
    want.samples = (Uint16)(frames > 0 && frames <= 8192 ? frames : 512);
    want.callback = sdl_cb;
    want.userdata = s;
    s->ch = out->channelCount;
    s->cb = cb;
    s->user = user;
    s->dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);   /* 0: SDL converts to what the phone wants */
    if (!s->dev) { free(s); return paDeviceUnavailable; }
    s->info.structVersion = 1;
    s->info.sampleRate = want.freq;
    s->info.outputLatency = (double)have.samples / (double)(have.freq > 0 ? have.freq : want.freq);
    *stream = s;
    return paNoError;
}
PaError Pa_CloseStream(PaStream *p)
{
    AStream *s = (AStream *)p;
    if (!s) return paBadStreamPtr;
    SDL_CloseAudioDevice(s->dev);
    free(s);
    return paNoError;
}
PaError Pa_StartStream(PaStream *p)
{
    AStream *s = (AStream *)p;
    if (!s) return paBadStreamPtr;
    s->active = 1;
    SDL_PauseAudioDevice(s->dev, 0);
    return paNoError;
}
PaError Pa_StopStream(PaStream *p)
{
    AStream *s = (AStream *)p;
    if (!s) return paBadStreamPtr;
    SDL_PauseAudioDevice(s->dev, 1);
    s->active = 0;
    return paNoError;
}
PaError Pa_AbortStream(PaStream *p) { return Pa_StopStream(p); }
PaError Pa_IsStreamActive(PaStream *p) { AStream *s = (AStream *)p; return s ? (s->active ? 1 : 0) : paBadStreamPtr; }
const PaStreamInfo *Pa_GetStreamInfo(PaStream *p) { AStream *s = (AStream *)p; return s ? &s->info : NULL; }
