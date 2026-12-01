#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# Ubuntu Touch: a free plugin as its own .click package, for Q-LiM (arm64, Ubuntu Touch 24.04-2.x).
# Q-LiM finds it by itself: it searches /opt/click.ubuntu.com/<package>/current/clap and .../vst3.
# Run ON an arm64 Ubuntu 24.04 (the GitHub ARM machine, see .github/workflows/build-ports.yml):
#   sh packaging/ubuntu-touch/build-plugin-click.sh dragonfly   -> build-plugins/qlim-dragonfly.georgeartacc_<ver>_arm64.click
# The package has no app of its own (nothing in the app list): only the plugin files, the libraries they need
# (found through RUNPATH, so they do not depend on Q-LiM's package) and the plugin's licence.
set -e
ID="$1"
J=$(nproc 2>/dev/null || echo 2)
case "$ID" in
    dragonfly)
        TITLE="Dragonfly Reverb for Q-LiM"
        DESC="Dragonfly Reverb plugins (Hall, Room, Plate, Early Reflections) by Michael Willis, for Q-LiM"
        URL=https://github.com/michaelwillis/dragonfly-reverb
        LIC="LICENSE"
        BUILD='make -k -j'"$J"' HAVE_JACK=false || true'   # -k: a part that does not build (e.g. LV2) never stops CLAP/VST3
        ;;
    *) echo "unknown plugin: $ID (known: dragonfly)"; exit 1 ;;
esac
NAME="qlim-$ID.georgeartacc"
S=/tmp/plugin-src-$ID
rm -rf "$S"
git clone --depth 1 --recursive --shallow-submodules "$URL" "$S"
TAG=$(git -C "$S" describe --tags --always 2>/dev/null | sed 's/^[^0-9]*//; s/[^0-9.].*//')
[ -n "$TAG" ] || TAG=1.0
VER="$TAG"
[ -n "$GITHUB_RUN_NUMBER" ] && VER="$VER.$GITHUB_RUN_NUMBER"
(cd "$S" && sh -c "$BUILD")

O=build-plugins/$ID; R=$O/root
rm -rf "$O"; mkdir -p "$R/clap" "$R/vst3" "$R/lib" "$R/licenses"
for f in "$S"/bin/*.clap; do [ -e "$f" ] && cp -r "$f" "$R/clap/"; done
for f in "$S"/bin/*.vst3; do [ -e "$f" ] && cp -r "$f" "$R/vst3/"; done
cp "$S/$LIC" "$R/licenses/$ID-LICENSE"
cp LICENSE "$R/licenses/Q-LiM-packaging-LICENSE"
echo "plugins:"; ls "$R/clap" "$R/vst3"
[ -n "$(ls "$R/clap" "$R/vst3")" ] || { echo "no CLAP or VST3 was built"; exit 1; }

# the libraries the plugins need, except the base every Ubuntu Touch has
SKIP='^(ld-linux|libc\.|libm\.|libdl\.|librt\.|libpthread\.|libgcc_s|libstdc\+\+|libEGL|libGLES|libGL\.|libGLX|libGLdispatch|libOpenGL|libhybris|libwayland-|libdrm|libgbm)'
PL=$(find "$R/clap" "$R/vst3" -type f \( -name '*.clap' -o -name '*.so' \))
for p in $PL; do ldd "$p" | awk '/=> \//{print $3}'; done | sort -u | while read -r lib; do
    n=$(basename "$lib")
    echo "$n" | grep -Eq "$SKIP" && continue
    cp -L "$lib" "$R/lib/"
done
echo "libraries:"; ls "$R/lib"
# each plugin file looks for them in the package's lib folder
for p in $PL; do
    case "$p" in
        "$R"/clap/*) patchelf --set-rpath '$ORIGIN/../lib' "$p" ;;
        *)           patchelf --set-rpath '$ORIGIN/../../../lib' "$p" ;;   # vst3/X.vst3/Contents/aarch64-linux/X.so
    esac
done
for l in "$R"/lib/*; do patchelf --set-rpath '$ORIGIN' "$l" 2>/dev/null || true; done

SIZE=$(du -sk "$R" | cut -f1)
cat > "$R/manifest.json" <<MAN
{
    "name": "$NAME",
    "title": "$TITLE",
    "description": "$DESC",
    "version": "$VER",
    "architecture": "arm64",
    "framework": "ubuntu-touch-24.04-2.x",
    "maintainer": "Georgi Stanimirov Ivanov <georgeartacc@proton.me>",
    "installed-size": "$SIZE",
    "hooks": {}
}
MAN
cd "$O" && click build --no-validate root && ls -la ./*.click
