#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# 2.3: the Ubuntu Touch .click (arm64, Ubuntu Touch 24.04-2.x). Run ON an arm64 Ubuntu 24.04 (the GitHub ARM machine
# in an ubuntu:24.04 container - see .github/workflows/build-ports.yml):
#   apt install build-essential pkg-config libsdl2-dev libsdl2-ttf-dev portaudio19-dev libsndfile1-dev librtmidi-dev \
#               libx11-dev libasound2-plugins click
#   sh packaging/ubuntu-touch/build-click.sh      -> build-click/qlim.georgeartacc_<version>_arm64.click
# Ubuntu Touch has no SDL2 (and few other libraries): everything Q-LiM needs goes into the package, except the
# system's own base (C library, graphics through the phone's drivers, Wayland, PulseAudio).
set -e
VER=$(sed -n 's/^#define QLIM_VERSION *"\(.*\)"/\1/p' src/version.h)
# 2.3: every GitHub build gets a higher number (2.2.6.31 ...) - the tablet installs it over the old one
[ -n "$GITHUB_RUN_NUMBER" ] && VER="$VER.$GITHUB_RUN_NUMBER"
J=$(nproc 2>/dev/null || echo 2)
make -f Makefile.linux -j"$J" qlim QLIM_EXTRA_CFLAGS=-DQLIM_UBUNTU_TOUCH
cc -std=c11 -O2 -Wall -Ithird_party/onnxruntime/include $(pkg-config --cflags sndfile) src/sep/qlim_separate.c \
   -o qlim-separate $(pkg-config --libs sndfile) -ldl -lm
O=build-click; R=$O/root
rm -rf $O; mkdir -p $R/lib/alsa-lib $R/assets/icons
cp qlim qlim-separate $R/
strip --strip-debug $R/qlim $R/qlim-separate
cp assets/DejaVuSans.ttf $R/assets/
cp assets/icons/qlim-256.png $R/assets/icons/
cp LICENSE $R/
cp packaging/ubuntu-touch/qlim-ut.sh packaging/ubuntu-touch/qlim.desktop packaging/ubuntu-touch/qlim.apparmor \
   packaging/ubuntu-touch/qlim-content.json packaging/ubuntu-touch/qlim-open.qml $R/
chmod 755 $R/qlim-ut.sh
# the ALSA -> PulseAudio plugin
MA=$(dpkg-architecture -qDEB_HOST_MULTIARCH 2>/dev/null || echo aarch64-linux-gnu)
cp /usr/lib/$MA/alsa-lib/libasound_module_pcm_pulse.so /usr/lib/$MA/alsa-lib/libasound_module_ctl_pulse.so $R/lib/alsa-lib/
cp /usr/lib/$MA/alsa-lib/libasound_module_conf_pulse.so $R/lib/alsa-lib/ 2>/dev/null || true   # (2.3: no "cannot open" line in the log)
mkdir -p $R/share/alsa; cp -r /usr/share/alsa/* $R/share/alsa/ 2>/dev/null || true
# 2.3: pactl (lists the PulseAudio outputs for qlim-ut.sh), in case the phone has none
mkdir -p $R/bin; cp /usr/bin/pactl $R/bin/ 2>/dev/null || true
# the libraries: everything that ldd finds, except the base the phone has (and must be its own: the graphics driver)
SKIP='^(ld-linux|libc\.|libm\.|libdl\.|librt\.|libpthread\.|libgcc_s|libstdc\+\+|libEGL|libGLES|libGL\.|libGLX|libGLdispatch|libOpenGL|libhybris|libwayland-|libxkbcommon|libpulse|libdbus|libsystemd|libudev|libdrm|libgbm|libasound\.)'
# 2.3: plugins are NOT in the Q-LiM package (they will be separate OpenStore packages). build_dpf is kept for those:
# QLIM_UT_PLUGINS=1 builds Dragonfly Reverb (GPL-3) into this package for tests - with its own windows (X11 + OpenGL,
# shown on the tablet through Xwayland), CLAP and VST3. A failed plugin build never stops the package.
mkdir -p $R/plugins/clap $R/plugins/vst3
build_dpf() {   # $1 = git url, $2 = folder
    rm -rf "/tmp/$2"
    git clone --depth 1 --recursive --shallow-submodules "$1" "/tmp/$2" >/dev/null 2>&1 || { echo "plugins: cannot get $2"; return; }
    make -k -C "/tmp/$2" -j"$J" HAVE_JACK=false >"/tmp/$2.log" 2>&1 ||
        echo "plugins: $2 built only in part (see the log)"
    for f in /tmp/$2/bin/*.clap; do [ -e "$f" ] && cp -r "$f" $R/plugins/clap/; done
    for f in /tmp/$2/bin/*.vst3; do [ -e "$f" ] && cp -r "$f" $R/plugins/vst3/; done
    tail -5 "/tmp/$2.log"
}
if [ -n "$QLIM_UT_PLUGINS" ]; then
    build_dpf https://github.com/michaelwillis/dragonfly-reverb dragonfly
    echo "plugins in the package:"; ls $R/plugins/clap $R/plugins/vst3
fi
for bin in $R/qlim $R/qlim-separate $R/lib/alsa-lib/*.so $R/bin/* $R/plugins/clap/*.clap $(find $R/plugins/vst3 -name '*.so' 2>/dev/null); do
    ldd "$bin" | awk '/=> \//{print $3}'
done | sort -u | while read -r lib; do
    n=$(basename "$lib")
    if echo "$n" | grep -Eq "$SKIP"; then continue; fi
    cp -L "$lib" $R/lib/
done
# libasound: ours (the same Ubuntu 24.04 as the phone), so its pulse plugin above surely fits
cp -L $(ldconfig -p | awk '/libasound\.so\.2 /{print $NF; exit}') $R/lib/libasound.so.2 2>/dev/null || true
echo "libraries in the package:"; ls $R/lib
SIZE=$(du -sk $R | cut -f1)
cat > $R/manifest.json <<MAN
{
    "name": "qlim.georgeartacc",
    "title": "Q-LiM",
    "description": "Live clip launcher: clips and scenes, mixer, plugins, MIDI",
    "version": "$VER",
    "architecture": "arm64",
    "framework": "ubuntu-touch-24.04-2.x",
    "maintainer": "Georgi Stanimirov Ivanov <georgeartacc@proton.me>",
    "installed-size": "$SIZE",
    "hooks": {
        "qlim": {
            "apparmor": "qlim.apparmor",
            "desktop": "qlim.desktop",
            "content-hub": "qlim-content.json"
        }
    }
}
MAN
cd $O && click build --no-validate root && ls -la ./*.click
