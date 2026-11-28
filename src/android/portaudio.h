/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: there is no PortAudio. This file stands in for <portaudio.h> with ONLY the parts Q-LiM uses; behind it is
 * SDL's audio (on Android SDL uses AAudio, or OpenSL ES on old phones) - see pa_android.c. Same names and meanings. */
#ifndef QLIM_ANDROID_PORTAUDIO_H
#define QLIM_ANDROID_PORTAUDIO_H
#ifdef __cplusplus
extern "C" {
#endif

typedef int PaError;
typedef int PaDeviceIndex;
typedef int PaHostApiIndex;
typedef double PaTime;
typedef unsigned long PaSampleFormat;
typedef unsigned long PaStreamFlags;
typedef unsigned long PaStreamCallbackFlags;
typedef void PaStream;

enum { paNoError = 0, paNotInitialized = -10000, paUnanticipatedHostError, paInvalidChannelCount,
       paInvalidSampleRate, paInvalidDevice = -9996, paInvalidFlag, paSampleFormatNotSupported,
       paBadIODeviceCombination, paInsufficientMemory, paBufferTooBig, paBufferTooSmall, paNullCallback,
       paBadStreamPtr, paTimedOut, paInternalError, paDeviceUnavailable };

#define paNoDevice ((PaDeviceIndex)-1)
#define paFloat32 ((PaSampleFormat)0x00000001)
#define paNonInterleaved ((PaSampleFormat)0x80000000)
#define paFramesPerBufferUnspecified (0)
#define paNoFlag ((PaStreamFlags)0)
#define paClipOff ((PaStreamFlags)0x00000001)
#define paInputUnderflow  ((PaStreamCallbackFlags)0x00000001)
#define paInputOverflow   ((PaStreamCallbackFlags)0x00000002)
#define paOutputUnderflow ((PaStreamCallbackFlags)0x00000004)
#define paOutputOverflow  ((PaStreamCallbackFlags)0x00000008)

typedef enum PaHostApiTypeId {
    paInDevelopment = 0, paDirectSound = 1, paMME = 2, paASIO = 3, paSoundManager = 4, paCoreAudio = 5,
    paOSS = 7, paALSA = 8, paAL = 9, paBeOS = 10, paWDMKS = 11, paJACK = 12, paWASAPI = 13,
    paAudioScienceHPI = 14, paAudioIO = 15, paPulseAudio = 16,
    paAndroidSDL = 100                              /* Q-LiM's own: the Android stand-in */
} PaHostApiTypeId;

typedef struct PaHostApiInfo {
    int structVersion;
    PaHostApiTypeId type;
    const char *name;
    int deviceCount;
    PaDeviceIndex defaultInputDevice;
    PaDeviceIndex defaultOutputDevice;
} PaHostApiInfo;

typedef struct PaDeviceInfo {
    int structVersion;
    const char *name;
    PaHostApiIndex hostApi;
    int maxInputChannels;
    int maxOutputChannels;
    PaTime defaultLowInputLatency;
    PaTime defaultLowOutputLatency;
    PaTime defaultHighInputLatency;
    PaTime defaultHighOutputLatency;
    double defaultSampleRate;
} PaDeviceInfo;

typedef struct PaStreamParameters {
    PaDeviceIndex device;
    int channelCount;
    PaSampleFormat sampleFormat;
    PaTime suggestedLatency;
    void *hostApiSpecificStreamInfo;
} PaStreamParameters;

typedef struct PaStreamCallbackTimeInfo {
    PaTime inputBufferAdcTime;
    PaTime currentTime;
    PaTime outputBufferDacTime;
} PaStreamCallbackTimeInfo;

typedef struct PaStreamInfo {
    int structVersion;
    PaTime inputLatency;
    PaTime outputLatency;
    double sampleRate;
} PaStreamInfo;

typedef enum PaStreamCallbackResult { paContinue = 0, paComplete = 1, paAbort = 2 } PaStreamCallbackResult;

typedef int PaStreamCallback(const void *input, void *output, unsigned long frameCount,
                             const PaStreamCallbackTimeInfo *timeInfo, PaStreamCallbackFlags statusFlags, void *userData);

PaError Pa_Initialize(void);
PaError Pa_Terminate(void);
const char *Pa_GetErrorText(PaError errorCode);
const char *Pa_GetVersionText(void);
PaHostApiIndex Pa_GetHostApiCount(void);
const PaHostApiInfo *Pa_GetHostApiInfo(PaHostApiIndex hostApi);
PaHostApiIndex Pa_HostApiTypeIdToHostApiIndex(PaHostApiTypeId type);
PaDeviceIndex Pa_GetDeviceCount(void);
PaDeviceIndex Pa_GetDefaultOutputDevice(void);
PaDeviceIndex Pa_GetDefaultInputDevice(void);
const PaDeviceInfo *Pa_GetDeviceInfo(PaDeviceIndex device);
PaError Pa_OpenStream(PaStream **stream, const PaStreamParameters *inputParameters,
                      const PaStreamParameters *outputParameters, double sampleRate, unsigned long framesPerBuffer,
                      PaStreamFlags streamFlags, PaStreamCallback *streamCallback, void *userData);
PaError Pa_CloseStream(PaStream *stream);
PaError Pa_StartStream(PaStream *stream);
PaError Pa_StopStream(PaStream *stream);
PaError Pa_AbortStream(PaStream *stream);
PaError Pa_IsStreamActive(PaStream *stream);
const PaStreamInfo *Pa_GetStreamInfo(PaStream *stream);

#ifdef __cplusplus
}
#endif
#endif
