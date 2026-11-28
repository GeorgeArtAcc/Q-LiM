# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# Android (ndk-build): the program as libmain.so, started by SDL's Java part. Used by packaging/android/build-apk.sh,
# which sets QLIM_ROOT (this repository), QLIM_SNDFILE (libsndfile built for Android) and QLIM_RTMIDI (RtMidi's source).
LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := sndfile
LOCAL_SRC_FILES := $(QLIM_SNDFILE)/lib/libsndfile.a
LOCAL_EXPORT_C_INCLUDES := $(QLIM_SNDFILE)/include
include $(PREBUILT_STATIC_LIBRARY)

# the codecs behind libsndfile (FLAC, Ogg Vorbis, Opus, MP3 in and out)
define qlim_codec
include $$(CLEAR_VARS)
LOCAL_MODULE := $(1)
LOCAL_SRC_FILES := $$(QLIM_SNDFILE)/lib/lib$(1).a
include $$(PREBUILT_STATIC_LIBRARY)
endef
QLIM_CODECS := FLAC vorbisenc vorbis opus ogg mpg123 mp3lame
$(foreach c,$(QLIM_CODECS),$(eval $(call qlim_codec,$(c))))

include $(CLEAR_VARS)
LOCAL_MODULE := main
Q := $(QLIM_ROOT)
LOCAL_C_INCLUDES := $(Q)/src/android $(Q)/src $(Q)/third_party/rubberband $(Q)/third_party/lv2 $(Q)/third_party/lilv \
                    $(Q)/third_party/clap/include $(Q)/third_party/vst3 $(Q)/third_party/signalsmith \
                    $(Q)/third_party/signalsmith/linear/include $(QLIM_RTMIDI)
# Linux-only parts -> stand-ins: PipeWire + LV2 (win/stubs_win.c), plugin windows (mac/plugwin_mac.c),
# PortAudio -> android/pa_android.c (Android's AAudio, low latency), RtMidi with Android's own MIDI (AMidi, USB MIDI devices)
LOCAL_SRC_FILES := \
    $(addprefix $(Q)/src/, main.c audio.c session.c wav.c ui.c filebrowser.c project.c settings.c theme.c stream.c \
        diskinfo.c dsp_meter.c devwatch.c stream_sndfile.c stream_resample.c mixer.c midiq.c midimap.c smf.c peaks.c \
        sdlgfx.c logo_font.c dropfiles.c undo.c ui_dialogs.c ui_settings.c ui_midi.c ui_wave.c ui_device.c \
        ui_channels.c ui_topbar.c export.c separate.c schedule.c surround.c mcfile.c outx.c perf.c bpm.c stretch.c \
        applog.c edit.c plugins.c plughost.c plugbridge.c host_vst2.c host_clap.c fxchain.c \
        win/stubs_win.c mac/plugwin_mac.c android/pa_android.c android/dialogs_android.c android/decode_android.c \
        midi.cpp host_vst3.cpp pitchshift.cpp) \
    $(Q)/third_party/rubberband/single/RubberBandSingle.cpp \
    $(QLIM_RTMIDI)/RtMidi.cpp
LOCAL_CFLAGS := -O2 -DHAVE_RUBBERBAND -D__AMIDI__ -Wall -Wno-unused-parameter -Wno-unused-function -Wno-deprecated-declarations \
                -Wno-unused-variable -Wno-sign-compare
LOCAL_CONLYFLAGS := -std=c11
LOCAL_CPPFLAGS := -std=c++2b -fexceptions -frtti
LOCAL_SHARED_LIBRARIES := SDL2 SDL2_ttf
LOCAL_STATIC_LIBRARIES := sndfile $(QLIM_CODECS)
LOCAL_LDLIBS := -llog -landroid -lamidi -laaudio -lmediandk -ldl -lm
include $(BUILD_SHARED_LIBRARY)
