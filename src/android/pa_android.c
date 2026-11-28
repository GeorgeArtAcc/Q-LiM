/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: the few PortAudio calls Q-LiM makes, done directly with AAudio - Android's own low-latency audio
 * (Android 8.1+; Q-LiM needs 10+). Only on Android: the desktop versions use the real PortAudio.
 *   - low-latency mode and EXCLUSIVE access to the sound hardware when Android allows it (else shared);
 *   - Android calls Q-LiM's mixer straight from its real-time audio thread (no extra buffer in between);
 *   - the devices Android has: the phone's speaker, wired / USB / Bluetooth headphones, USB audio interfaces
 *     (all their channels), HDMI ... - chosen in Edit -> Audio like on a computer. "Default" follows Android
 *     (plug in headphones and the sound moves there);
 *   - recording: a USB interface's inputs, or the phone's microphone ("Phone speaker + microphone"); Android
 *     asks for the microphone permission the first time;
 *   - a device that goes away (USB unplugged, Bluetooth off): the stream is opened again on Android's default.
 * The buffer size from Edit -> Audio is the latency: at least two of the hardware's own blocks ("bursts"). */
#include "portaudio.h"
#include <aaudio/AAudio.h>
#include <SDL.h>
#include <SDL_system.h>
#include <jni.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <android/log.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Q-LiM", __VA_ARGS__)

/* ---------------- the devices ---------------- */
#define MAXDEV 32
typedef struct {
    char name[96];
    int out_id, in_id;          /* AAudio device ids; 0 = Android chooses */
    int max_out, max_in;
    int rate;
} ADev;

static ADev g_dev[MAXDEV];
static PaDeviceInfo g_info[MAXDEV];
static int g_ndev;
static PaHostApiInfo g_api = { 1, paAndroidAAudio, "Android (AAudio)", 0, paNoDevice, 0 };
static int g_init;

static const char *type_name(int t)
{
    switch (t) {
    case 2:  return "Phone speaker";
    case 3:  return "Wired headset";
    case 4:  return "Wired headphones";
    case 5:  return "Line out";
    case 6:  return "Digital out";
    case 8:  return "Bluetooth";
    case 9:  return "HDMI";
    case 11: return "USB";
    case 12: return "USB accessory";
    case 13: return "Dock";
    case 22: return "USB headset";
    case 23: return "Hearing aid";
    case 26: return "Bluetooth LE";
    case 27: return "Bluetooth LE speaker";
    default: return NULL;            /* earpiece, phone line, internal routes ...: not for music */
    }
}

static ADev *add_dev(const char *name)
{
    if (g_ndev >= MAXDEV) return NULL;
    ADev *d = &g_dev[g_ndev++];
    memset(d, 0, sizeof *d);
    snprintf(d->name, sizeof d->name, "%s", name);
    d->rate = 48000;
    return d;
}

/* QlimActivity.audioDevices(): "O|id|type|maxch|rate|name" and "I|..." lines (packaging/android/QlimActivity.java) */
static void scan_devices(void)
{
    g_ndev = 0;
    ADev *def = add_dev("Default (Android chooses)");
    def->max_out = 2;

    JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    if (!env || !act) return;
    (*env)->PushLocalFrame(env, 64);
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID m = (*env)->GetStaticMethodID(env, cls, "audioDevices", "()[Ljava/lang/String;");
    jobjectArray arr = m ? (jobjectArray)(*env)->CallStaticObjectMethod(env, cls, m) : NULL;
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); arr = NULL; }
    int mic_id = 0, mic_ch = 0;
    struct { int id, type, ch; char prod[64]; } ins[MAXDEV];
    int nin = 0;
    jsize n = arr ? (*env)->GetArrayLength(env, arr) : 0;
    for (jsize i = 0; i < n; ++i) {
        jstring js = (jstring)(*env)->GetObjectArrayElement(env, arr, i);
        const char *c = js ? (*env)->GetStringUTFChars(env, js, NULL) : NULL;
        if (c) {
            char dir = 0, prod[64] = "";
            int id = 0, type = 0, ch = 0, rate = 0;
            if (sscanf(c, "%c|%d|%d|%d|%d|%63[^\n]", &dir, &id, &type, &ch, &rate, prod) >= 5) {
                const char *tn = type_name(type);
                if (dir == 'O' && tn) {
                    char nm[96];
                    if (prod[0] && (type == 8 || type == 11 || type == 12 || type == 22 || type == 26 || type == 27))
                        snprintf(nm, sizeof nm, "%s: %s", tn, prod);
                    else snprintf(nm, sizeof nm, "%s", tn);
                    ADev *d = add_dev(nm);
                    if (d) { d->out_id = id; d->max_out = ch > 0 ? ch : 2; if (rate > 0) d->rate = rate; d->in_id = type; /* type for now */ }
                } else if (dir == 'I') {
                    if (type == 15 && !mic_id) { mic_id = id; mic_ch = ch > 0 ? (ch > 2 ? 2 : ch) : 1; }
                    else if (nin < MAXDEV) { ins[nin].id = id; ins[nin].type = type; ins[nin].ch = ch > 0 ? ch : 2;
                                             snprintf(ins[nin].prod, sizeof ins[nin].prod, "%s", prod); nin++; }
                }
            }
            (*env)->ReleaseStringUTFChars(env, js, c);
        }
        if (js) (*env)->DeleteLocalRef(env, js);
    }
    (*env)->PopLocalFrame(env, NULL);
    (*env)->DeleteLocalRef(env, act);

    /* inputs join their output: the same USB interface / headset (same kind and product name) */
    int nout = g_ndev;
    for (int k = 1; k < nout; ++k) {
        ADev *d = &g_dev[k];
        int type = d->in_id;
        d->in_id = 0;
        for (int j = 0; j < nin; ++j) {
            bool usb = (type == 11 || type == 12 || type == 22) && (ins[j].type == 11 || ins[j].type == 12 || ins[j].type == 22);
            bool wired = (type == 3 && ins[j].type == 3);
            const char *p = strchr(d->name, ':');
            bool same = !p || !ins[j].prod[0] || !strcmp(p + 2, ins[j].prod);
            if ((usb || wired) && same && ins[j].id) { d->in_id = ins[j].id; d->max_in = ins[j].ch; ins[j].id = 0; break; }
        }
    }
    if (mic_id) {                        /* recording with the phone itself: its own entry (asks for the microphone) */
        ADev *d = add_dev("Phone speaker + microphone");
        if (d) { d->max_out = 2; d->in_id = mic_id; d->max_in = mic_ch; }
    }
}

static void fill_infos(void)
{
    for (int i = 0; i < g_ndev; ++i) {
        PaDeviceInfo *pi = &g_info[i];
        memset(pi, 0, sizeof *pi);
        pi->structVersion = 2;
        pi->name = g_dev[i].name;
        pi->hostApi = 0;
        pi->maxInputChannels = g_dev[i].max_in;
        pi->maxOutputChannels = g_dev[i].max_out;
        pi->defaultLowInputLatency = pi->defaultLowOutputLatency = 0.005;
        pi->defaultHighInputLatency = pi->defaultHighOutputLatency = 0.040;
        pi->defaultSampleRate = g_dev[i].rate;
    }
    g_api.deviceCount = g_ndev;
    g_api.defaultOutputDevice = 0;
    g_api.defaultInputDevice = paNoDevice;   /* recording only when a device with inputs is chosen */
}

PaError Pa_Initialize(void)
{
    if (g_init++ == 0) { scan_devices(); fill_infos(); }
    return paNoError;
}
PaError Pa_Terminate(void)
{
    if (g_init > 0) g_init--;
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
    case paDeviceUnavailable: return "The audio device could not be opened";
    case paSampleFormatNotSupported: return "Sample format not supported";
    default: return "Android audio error";
    }
}
const char *Pa_GetVersionText(void) { return "AAudio (Android)"; }
PaHostApiIndex Pa_GetHostApiCount(void) { return 1; }
const PaHostApiInfo *Pa_GetHostApiInfo(PaHostApiIndex i) { return i == 0 ? &g_api : NULL; }
PaHostApiIndex Pa_HostApiTypeIdToHostApiIndex(PaHostApiTypeId t) { return t == paAndroidAAudio ? 0 : -9979; }
PaDeviceIndex Pa_GetDeviceCount(void) { return g_ndev; }
PaDeviceIndex Pa_GetDefaultOutputDevice(void) { return g_ndev > 0 ? 0 : paNoDevice; }
PaDeviceIndex Pa_GetDefaultInputDevice(void) { return paNoDevice; }
const PaDeviceInfo *Pa_GetDeviceInfo(PaDeviceIndex d) { return (d >= 0 && d < g_ndev) ? &g_info[d] : NULL; }

/* ---------------- the stream ---------------- */
typedef struct {
    pthread_mutex_t lock;
    AAudioStream *out, *in;
    int out_id, in_id, och, ich, rate, frames;
    PaStreamCallback *cb;
    void *user;
    PaStreamInfo info;
    atomic_int active;
    atomic_int closing;
    atomic_int reopening;
    int32_t last_xruns;
    float *inbuf;
    int inbuf_frames;
} AStream;

static aaudio_data_callback_result_t data_cb(AAudioStream *st, void *u, void *audio, int32_t frames)
{
    AStream *s = (AStream *)u;
    const void *in = NULL;
    if (s->in && s->inbuf && frames <= s->inbuf_frames) {
        int32_t got = AAudioStream_read(s->in, s->inbuf, frames, 0);    /* never waits */
        if (got < 0) got = 0;
        if (got < frames)
            memset(s->inbuf + (size_t)got * (size_t)s->ich, 0, (size_t)(frames - got) * (size_t)s->ich * sizeof(float));
        in = s->inbuf;
    }
    PaStreamCallbackFlags fl = 0;
    int32_t x = AAudioStream_getXRunCount(st);
    if (x > s->last_xruns) { fl |= paOutputUnderflow; s->last_xruns = x; }
    PaStreamCallbackTimeInfo ti = { 0, 0, 0 };
    if (s->cb(in, audio, (unsigned long)frames, &ti, fl, s->user) != paContinue) {
        memset(audio, 0, (size_t)frames * (size_t)s->och * sizeof(float));
        atomic_store(&s->active, 0);
        return AAUDIO_CALLBACK_RESULT_STOP;
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void err_cb(AAudioStream *st, void *u, aaudio_result_t e);

static aaudio_result_t open_one(AStream *s, aaudio_direction_t dir, int devid, int ch, AAudioStream **res)
{
    aaudio_result_t r = AAUDIO_ERROR_INTERNAL;
    for (int pass = 0; pass < 2; ++pass) {          /* exclusive first, then shared */
        AAudioStreamBuilder *b = NULL;
        if (AAudio_createStreamBuilder(&b) != AAUDIO_OK || !b) return AAUDIO_ERROR_NO_MEMORY;
        AAudioStreamBuilder_setDirection(b, dir);
        if (devid > 0) AAudioStreamBuilder_setDeviceId(b, devid);
        AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
        AAudioStreamBuilder_setChannelCount(b, ch);
        AAudioStreamBuilder_setSampleRate(b, s->rate);
        AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setSharingMode(b, pass == 0 ? AAUDIO_SHARING_MODE_EXCLUSIVE : AAUDIO_SHARING_MODE_SHARED);
        if (dir == AAUDIO_DIRECTION_OUTPUT) {
            AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
            AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
            AAudioStreamBuilder_setDataCallback(b, data_cb, s);
            AAudioStreamBuilder_setErrorCallback(b, err_cb, s);
        } else {
            AAudioStreamBuilder_setInputPreset(b, AAUDIO_INPUT_PRESET_UNPROCESSED);   /* no voice processing */
        }
        r = AAudioStreamBuilder_openStream(b, res);
        AAudioStreamBuilder_delete(b);
        if (r == AAUDIO_OK) break;
    }
    if (r != AAUDIO_OK) return r;
    if (dir == AAUDIO_DIRECTION_OUTPUT) {
        int32_t burst = AAudioStream_getFramesPerBurst(*res);
        if (burst <= 0) burst = 192;
        int32_t want = burst * 2;
        if (s->frames > want) want = ((s->frames + burst - 1) / burst) * burst;   /* the user's buffer = the latency */
        AAudioStream_setBufferSizeInFrames(*res, want);
    }
    LOGI("AAudio %s: device %d, %d ch, %d Hz, %s, buffer %d (burst %d)",
         dir == AAUDIO_DIRECTION_OUTPUT ? "out" : "in", AAudioStream_getDeviceId(*res),
         AAudioStream_getChannelCount(*res), AAudioStream_getSampleRate(*res),
         AAudioStream_getSharingMode(*res) == AAUDIO_SHARING_MODE_EXCLUSIVE ? "exclusive" : "shared",
         AAudioStream_getBufferSizeInFrames(*res), AAudioStream_getFramesPerBurst(*res));
    return AAUDIO_OK;
}

static void close_streams(AStream *s)
{
    if (s->out) { AAudioStream_requestStop(s->out); AAudioStream_close(s->out); s->out = NULL; }
    if (s->in)  { AAudioStream_requestStop(s->in);  AAudioStream_close(s->in);  s->in = NULL; }
}

static bool open_streams(AStream *s)
{
    if (open_one(s, AAUDIO_DIRECTION_OUTPUT, s->out_id, s->och, &s->out) != AAUDIO_OK) return false;
    if (s->ich > 0 && open_one(s, AAUDIO_DIRECTION_INPUT, s->in_id, s->ich, &s->in) != AAUDIO_OK)
        s->in = NULL;                                   /* plays without recording */
    s->info.structVersion = 1;
    s->info.sampleRate = AAudioStream_getSampleRate(s->out);
    s->info.outputLatency = (double)AAudioStream_getBufferSizeInFrames(s->out) / (double)(s->info.sampleRate > 0 ? s->info.sampleRate : 48000);
    s->info.inputLatency = s->info.outputLatency;
    s->last_xruns = 0;
    return true;
}

static void start_streams(AStream *s)
{
    if (s->in) AAudioStream_requestStart(s->in);
    if (s->out) AAudioStream_requestStart(s->out);
}

/* the device went away (unplugged, routing changed): open again - from another thread, as AAudio asks */
static void *reopen_thread(void *u)
{
    AStream *s = (AStream *)u;
    pthread_mutex_lock(&s->lock);
    if (!atomic_load(&s->closing)) {
        bool was = atomic_load(&s->active) != 0;
        close_streams(s);
        if (!open_streams(s)) {                         /* the chosen device is gone: Android's default */
            s->out_id = 0; s->in_id = 0;
            open_streams(s);
        }
        if (s->out && was) start_streams(s);
        atomic_store(&s->active, s->out && was ? 1 : 0);
    }
    atomic_store(&s->reopening, 0);
    pthread_mutex_unlock(&s->lock);
    return NULL;
}

static void err_cb(AAudioStream *st, void *u, aaudio_result_t e)
{
    (void)st;
    AStream *s = (AStream *)u;
    LOGI("AAudio stream error %d: opening the device again", (int)e);
    if (atomic_load(&s->closing) || atomic_exchange(&s->reopening, 1)) return;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, reopen_thread, s) != 0) atomic_store(&s->reopening, 0);
    pthread_attr_destroy(&a);
}

PaError Pa_OpenStream(PaStream **stream, const PaStreamParameters *in, const PaStreamParameters *out,
                      double rate, unsigned long frames, PaStreamFlags flags, PaStreamCallback *cb, void *user)
{
    (void)flags;
    if (!stream || !cb) return paNullCallback;
    *stream = NULL;
    if (!out || out->device < 0 || out->device >= g_ndev) return paInvalidDevice;
    if (out->channelCount < 1 || out->channelCount > g_dev[out->device].max_out) return paInvalidChannelCount;
    if (out->sampleFormat != paFloat32) return paSampleFormatNotSupported;
    if (in) {
        if (in->device < 0 || in->device >= g_ndev || g_dev[in->device].max_in < 1) return paInvalidDevice;
        if (in->channelCount < 1 || in->channelCount > g_dev[in->device].max_in) return paInvalidChannelCount;
        if (!SDL_AndroidRequestPermission("android.permission.RECORD_AUDIO")) return paDeviceUnavailable;
    }
    AStream *s = calloc(1, sizeof *s);
    if (!s) return paInsufficientMemory;
    pthread_mutex_init(&s->lock, NULL);
    s->out_id = g_dev[out->device].out_id;
    s->och = out->channelCount;
    s->in_id = in ? g_dev[in->device].in_id : 0;
    s->ich = in ? in->channelCount : 0;
    s->rate = rate > 0 ? (int)(rate + 0.5) : g_dev[out->device].rate;
    s->frames = (int)frames;
    s->cb = cb;
    s->user = user;
    if (s->ich > 0) {
        s->inbuf_frames = 8192;
        s->inbuf = calloc((size_t)s->inbuf_frames * (size_t)s->ich, sizeof(float));
    }
    if (!open_streams(s) || (s->ich > 0 && !s->in)) {
        close_streams(s);
        free(s->inbuf);
        pthread_mutex_destroy(&s->lock);
        free(s);
        return paDeviceUnavailable;                    /* (with input: Q-LiM tries again without it) */
    }
    *stream = s;
    return paNoError;
}

PaError Pa_CloseStream(PaStream *p)
{
    AStream *s = (AStream *)p;
    if (!s) return paBadStreamPtr;
    atomic_store(&s->closing, 1);
    pthread_mutex_lock(&s->lock);                      /* waits for a reopen in progress */
    close_streams(s);
    pthread_mutex_unlock(&s->lock);
    while (atomic_load(&s->reopening)) SDL_Delay(5);
    pthread_mutex_destroy(&s->lock);
    free(s->inbuf);
    free(s);
    return paNoError;
}

PaError Pa_StartStream(PaStream *p)
{
    AStream *s = (AStream *)p;
    if (!s) return paBadStreamPtr;
    pthread_mutex_lock(&s->lock);
    atomic_store(&s->active, 1);
    start_streams(s);
    pthread_mutex_unlock(&s->lock);
    return paNoError;
}

PaError Pa_StopStream(PaStream *p)
{
    AStream *s = (AStream *)p;
    if (!s) return paBadStreamPtr;
    pthread_mutex_lock(&s->lock);
    if (s->out) AAudioStream_requestStop(s->out);
    if (s->in) AAudioStream_requestStop(s->in);
    atomic_store(&s->active, 0);
    pthread_mutex_unlock(&s->lock);
    return paNoError;
}

PaError Pa_AbortStream(PaStream *p) { return Pa_StopStream(p); }
PaError Pa_IsStreamActive(PaStream *p) { AStream *s = (AStream *)p; return s ? (atomic_load(&s->active) ? 1 : 0) : paBadStreamPtr; }
const PaStreamInfo *Pa_GetStreamInfo(PaStream *p) { AStream *s = (AStream *)p; return s ? &s->info : NULL; }
