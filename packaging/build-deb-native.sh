#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# 2.3: Q-LiM + a .deb ON the machine itself, with the system's own libraries (used for Linux on ARM: Raspberry Pi,
# ARM laptops, the GitHub ARM machines). The package's "Depends" come from dpkg-shlibdeps, so it fits the system it
# was built on (or a newer one).
#   sudo apt install build-essential pkg-config libsdl2-dev libsdl2-ttf-dev portaudio19-dev libsndfile1-dev \
#                    librtmidi-dev libx11-dev dpkg-dev
#   sh packaging/build-deb-native.sh [BUILD] [CODE]      -> build-deb/qlim_<version>-<BUILD>_<arch>[-CODE].deb
set -e
BUILD=${1:-1}; CODE=${2:-}
VER=$(sed -n 's/^#define QLIM_VERSION *"\(.*\)"/\1/p' src/version.h)
ARCH=$(dpkg --print-architecture)
J=$(nproc 2>/dev/null || echo 2)
make -f Makefile.linux -j"$J" qlim
cc -std=c11 -O2 -Wall -Ithird_party/onnxruntime/include $(pkg-config --cflags sndfile) src/sep/qlim_separate.c \
   -o qlim-separate $(pkg-config --libs sndfile) -ldl -lm
O=build-deb; R=$O/root
rm -rf $O; mkdir -p $R/DEBIAN $R/opt/qlim/assets $R/usr/bin $R/usr/share/applications $R/usr/share/mime/packages \
    $R/usr/share/doc/qlim
cp qlim qlim-separate $R/opt/qlim/
strip --strip-debug $R/opt/qlim/qlim $R/opt/qlim/qlim-separate
cp assets/DejaVuSans.ttf $R/opt/qlim/assets/
cp LICENSE $R/usr/share/doc/qlim/copyright
ln -s /opt/qlim/qlim $R/usr/bin/qlim
cp packaging/qlim.desktop $R/usr/share/applications/qlim.desktop
cp packaging/qlim-project.xml $R/usr/share/mime/packages/qlim-project.xml
for s in 16 24 32 48 64 128 256 512; do
    mkdir -p $R/usr/share/icons/hicolor/${s}x${s}/apps $R/usr/share/icons/hicolor/${s}x${s}/mimetypes
    cp assets/icons/qlim-$s.png $R/usr/share/icons/hicolor/${s}x${s}/apps/qlim.png
    cp assets/icons/qlim-project-$s.png $R/usr/share/icons/hicolor/${s}x${s}/mimetypes/application-x-qlim-project.png
done
cp packaging/postinstall.sh $R/DEBIAN/postinst; cp packaging/postremove.sh $R/DEBIAN/postrm
chmod 755 $R/DEBIAN/postinst $R/DEBIAN/postrm
# the libraries it needs, from the system's own package database
mkdir -p $O/debian; printf 'Source: qlim\n\nPackage: qlim\nArchitecture: any\n' > $O/debian/control
DEPS=$(cd $O && dpkg-shlibdeps -O -e root/opt/qlim/qlim 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
SIZE=$(du -sk $R | cut -f1)
cat > $R/DEBIAN/control <<CTL
Package: qlim
Version: $VER-$BUILD
Architecture: $ARCH
Maintainer: Georgi Stanimirov Ivanov <georgeartacc@proton.me>
Installed-Size: $SIZE
Depends: $DEPS
Recommends: zenity
Section: sound
Priority: optional
Homepage: https://github.com/GeorgeArtAcc/Q-LiM
Description: Q-LiM - live clip launcher
 Clips and scenes, queue with crossfade, non-destructive cutting, tempo (Rubber Band),
 faders/routing, surround, MIDI, VST3/VST2/LV2/CLAP plugins, direct PipeWire output.
CTL
NAME=qlim_${VER}-${BUILD}_${ARCH}${CODE:+-$CODE}.deb
dpkg-deb --root-owner-group --build $R $O/$NAME
echo ">>> $O/$NAME"
