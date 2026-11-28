#!/bin/bash
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# Android test build (64-bit ARM phones/tablets, Android 10+): builds Q-LiM-<version>-android-arm64.apk.
# Needs: git, cmake, Java 17, the Android SDK + NDK (ANDROID_HOME, ANDROID_NDK_HOME) - all there on GitHub's
# ubuntu runners (see .github/workflows/build-ports.yml). The .apk is signed with a debug key: it installs by hand
# (allow "install unknown apps"); it is NOT a store version.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
W=${W:-$ROOT/build-android}
NDK=${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:-}}
[ -n "$NDK" ] && [ -d "$NDK" ] || { echo "ANDROID_NDK_HOME is not set"; exit 1; }
API=29
VER=$(sed -n 's/.*QLIM_VERSION *"\([^"]*\)".*/\1/p' "$ROOT/src/version.h" | head -1)
echo ">>> Q-LiM $VER for Android, NDK $NDK"
mkdir -p "$W"; cd "$W"

clone() { [ -d "$2" ] || git clone -q --depth 1 --branch "$3" --recurse-submodules --shallow-submodules "$1" "$2"; }
clone https://github.com/libsdl-org/SDL.git      SDL      release-2.30.9
clone https://github.com/libsdl-org/SDL_ttf.git  SDL_ttf  release-2.22.0
clone https://github.com/libsndfile/libsndfile.git libsndfile 1.2.2
clone https://github.com/thestk/rtmidi.git        rtmidi   6.0.0
# RtMidi's Android MIDI with Q-LiM's fixes (JNI from SDL, no Handler, local references freed)
if ! grep -q "qlim_android_env" rtmidi/RtMidi.cpp; then
    git -C rtmidi apply "$ROOT/packaging/android/rtmidi-6.0.0-android.patch"
fi

# ---- libsndfile (WAV, AIFF, CAF ... - no FLAC/OGG/MP3 in this first step) ----
if [ ! -f sndfile/lib/libsndfile.a ]; then
    cmake -S libsndfile -B sndfile-build -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_SHARED_LIBS=OFF -DENABLE_EXTERNAL_LIBS=OFF -DENABLE_MPEG=OFF -DBUILD_PROGRAMS=OFF \
        -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF -DENABLE_CPACK=OFF -DINSTALL_MANPAGES=OFF -DBUILD_REGTEST=OFF \
        -DCMAKE_INSTALL_PREFIX="$W/sndfile" -DCMAKE_INSTALL_LIBDIR=lib
    cmake --build sndfile-build -j4
    cmake --install sndfile-build
fi

# ---- the Android project: SDL's own template + Q-LiM ----
P=$W/project
rm -rf "$P"; cp -r SDL/android-project "$P"
J=$P/app/jni
ln -s "$W/SDL" "$J/SDL"
ln -s "$W/SDL_ttf" "$J/SDL_ttf"
rm -rf "$J/src"; mkdir -p "$J/src"
{ echo "QLIM_ROOT := $ROOT"; echo "QLIM_SNDFILE := $W/sndfile"; echo "QLIM_RTMIDI := $W/rtmidi"
  cat "$ROOT/packaging/android/Android.mk"; } > "$J/src/Android.mk"
cat > "$J/Application.mk" <<EOF
APP_ABI := arm64-v8a
APP_PLATFORM := android-$API
APP_STL := c++_shared
EOF
G=$P/app/build.gradle
sed -i -e "s/minSdkVersion [0-9]*/minSdkVersion $API/" \
       -e "s/APP_PLATFORM=android-[0-9]*/APP_PLATFORM=android-$API/" \
       -e "s/abiFilters 'armeabi-v7a', 'arm64-v8a', 'x86', 'x86_64'/abiFilters 'arm64-v8a'/" \
       -e "s/versionName \"1.0\"/versionName \"$VER\"/" \
       -e "s/defaultConfig {/defaultConfig {\n        applicationId \"io.github.georgeartacc.qlim\"/" "$G"
NDKV=$(sed -n 's/^Pkg.Revision *= *//p' "$NDK/source.properties")
sed -i "s/compileSdkVersion 34/compileSdkVersion 34\n    ndkVersion \"$NDKV\"/" "$G"
sed -i 's/<string name="app_name">[^<]*</<string name="app_name">Q-LiM</' "$P/app/src/main/res/values/strings.xml"
M=$P/app/src/main/AndroidManifest.xml
# landscape; "All files access" can be switched on in Android's settings -> Q-LiM may then read the phone's Music
sed -i -e 's|<uses-permission android:name="android.permission.VIBRATE" />|<uses-permission android:name="android.permission.VIBRATE" />\n    <uses-permission android:name="android.permission.MANAGE_EXTERNAL_STORAGE" />|' \
       -e 's|android:name="SDLActivity"|android:name="QlimActivity"\n            android:screenOrientation="sensorLandscape"|' "$M"
# Q-LiM's activity: SDL's + Android's Open/Save windows and the "All files access" page (see QlimActivity.java)
cp "$ROOT/packaging/android/QlimActivity.java" "$P/app/src/main/java/org/libsdl/app/"
mkdir -p "$P/app/src/main/java/com/yellowlab/rtmidi"
cp "$ROOT/packaging/android/MidiDeviceOpenedListener.java" "$P/app/src/main/java/com/yellowlab/rtmidi/"
sed -i 's|<uses-permission android:name="android.permission.VIBRATE" />|<uses-permission android:name="android.permission.VIBRATE" />\n    <uses-feature android:name="android.software.midi" android:required="false" />|' "$M"
mkdir -p "$P/app/src/main/assets"
cp "$ROOT/assets/DejaVuSans.ttf" "$P/app/src/main/assets/"
# the icon (if ImageMagick is there; otherwise SDL's)
if command -v convert >/dev/null; then
    for d in mdpi:48 hdpi:72 xhdpi:96 xxhdpi:144 xxxhdpi:192; do
        convert "$ROOT/assets/icons/qlim-1024.png" -resize "${d#*:}x${d#*:}" "$P/app/src/main/res/mipmap-${d%%:*}/ic_launcher.png" || true
    done
fi

cd "$P"
chmod +x gradlew
./gradlew --no-daemon assembleDebug
OUTF=$ROOT/build-android/Q-LiM-$VER-android-arm64.apk
cp app/build/outputs/apk/debug/app-debug.apk "$OUTF"
echo ">>> $OUTF"
