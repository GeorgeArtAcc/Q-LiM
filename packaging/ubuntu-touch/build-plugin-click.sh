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
        PVER=3.2.10                     # the plugin's own version (the clone has no tags)
        LIC="LICENSE"
        BUILD='make -k -j'"$J"' HAVE_JACK=false || true'   # -k: a part that does not build (e.g. LV2) never stops CLAP/VST3
        OUT=bin                         # where the .clap / .vst3 files end up (inside the source folder)
        SHOW=""                         # all plugins of the package are shown
        ;;
    lsp)
        TITLE="LSP Plugins for Q-LiM"
        DESC="LSP Plugins by Linux Studio Plugins Project (dynamics, multiband, analyzer, delay, filter ...), for Q-LiM"
        URL=https://github.com/lsp-plugins/lsp-plugins
        PVER=""                         # read from the source (project.mk) below
        LIC="COPYING"
        BUILD='make config FEATURES="clap vst3 ui" PREFIX=/usr && make fetch && make -j'"$J"' && make install DESTDIR="$PWD/inst"'
        OUT=inst/usr/lib
        # LSP is one file with ~200 plugins: Q-LiM shows only these (qlim-show.txt: a part of the name per line)
        SHOW="Compressor Stereo
Limiter Stereo
Gate Stereo
Expander Stereo
Dynamic Processor Stereo
Spectrum Analyzer x2
Crossover Stereo
Filter Stereo
Delay Stereo
Artistic Delay"
        ;;
    zlequalizer)
        TITLE="ZL Equalizer for Q-LiM"
        DESC="ZL Equalizer by ZL Audio (dynamic equalizer, up to 24 bands, spectrum), for Q-LiM"
        URL=https://github.com/ZL-Audio/ZLEqualizer
        PVER=""                         # read from the source (CMakeLists.txt) below
        LIC="LICENSE.md"
        BUILD='cmake -B Builds -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DZL_JUCE_FORMATS=VST3 -DZL_HWY_STATIC_TARGET=NEON -DZL_JUCE_COPY_PLUGIN=FALSE && cmake --build Builds --config Release'
        OUT=Builds/ZLEqualizer_artefacts/Release
        SHOW=""
        ;;
    *) echo "unknown plugin: $ID (known: dragonfly, lsp, zlequalizer)"; exit 1 ;;
esac
NAME="qlim-$ID.georgeartacc"
S=/tmp/plugin-src-$ID
rm -rf "$S"
git clone --depth 1 --recursive --shallow-submodules "$URL" "$S"
[ -n "$PVER" ] || PVER=$(sed -n 's/^ARTIFACT_VERSION *= *\([0-9.]*\).*/\1/p' "$S/project.mk" | head -1)
[ -n "$PVER" ] || PVER=$(sed -n 's/.*project([^)]*VERSION *\([0-9.]*\).*/\1/p' "$S/CMakeLists.txt" 2>/dev/null | head -1)
[ -n "$PVER" ] || PVER=1.0
VER="$PVER"
[ -n "$GITHUB_RUN_NUMBER" ] && VER="$VER.$GITHUB_RUN_NUMBER"
(cd "$S" && sh -c "$BUILD")

O=build-plugins/$ID; R=$O/root
rm -rf "$O"; mkdir -p "$R/clap" "$R/vst3" "$R/lib" "$R/licenses"
find "$S/$OUT" -maxdepth 2 -name '*.clap' -exec cp -r {} "$R/clap/" \;
find "$S/$OUT" -maxdepth 2 -name '*.vst3' -exec cp -r {} "$R/vst3/" \;
[ -n "$SHOW" ] && printf '%s\n' "$SHOW" > "$R/qlim-show.txt"
cp "$S/$LIC" "$R/licenses/$ID-LICENSE"
cp LICENSE "$R/licenses/Q-LiM-packaging-LICENSE"
echo "plugins:"; ls "$R/clap" "$R/vst3"
[ -n "$(ls "$R/clap" "$R/vst3")" ] || { echo "no CLAP or VST3 was built"; exit 1; }

# the libraries the plugins need, except the base every Ubuntu Touch has
SKIP='^(ld-linux|libc\.|libm\.|libdl\.|librt\.|libpthread\.|libgcc_s|libstdc\+\+|libEGL|libGLES|libGL\.|libGLX|libGLdispatch|libOpenGL|libhybris|libwayland-|libdrm|libgbm)'
plugin_files() { find "$R/clap" "$R/vst3" -type f \( -name '*.clap' -o -name '*.so' \); }   # (names may have spaces)
plugin_files | while IFS= read -r p; do LD_LIBRARY_PATH="$S/$OUT" ldd "$p" | awk '/=> \//{print $3}'; done | sort -u | while read -r lib; do
    n=$(basename "$lib")
    echo "$n" | grep -Eq "$SKIP" && continue
    cp -L "$lib" "$R/lib/"
done
echo "libraries:"; ls "$R/lib"
# each plugin file looks for them in the package's lib folder
plugin_files | while IFS= read -r p; do
    case "$p" in
        "$R"/clap/*) patchelf --set-rpath '$ORIGIN/../lib' "$p" ;;
        *)           patchelf --set-rpath '$ORIGIN/../../../../lib' "$p" ;;   # vst3/X.vst3/Contents/aarch64-linux/X.so -> root/lib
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
