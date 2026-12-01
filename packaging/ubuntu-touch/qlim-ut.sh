#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# Starts Q-LiM on Ubuntu Touch. What it does, in order:
#   1. uses the libraries from this package (Ubuntu Touch has no SDL2, PortAudio ...)
#   2. draws through Wayland (Lomiri)
#   3. sends ALSA sound to PulseAudio (the tablet's sound system), with the ALSA plugin from this package
#   4. starts the small "Open with Q-LiM" helper (qlim-open.qml), which hands files from the Files app to Q-LiM
#   5. starts Q-LiM; its messages go to ~/.cache/qlim.georgeartacc/qlim-log.txt (the app's own folder)
APP=$(dirname "$(readlink -f "$0")")
C="$HOME/.cache/qlim.georgeartacc"
mkdir -p "$C" "$HOME/.config/qlim"
export LD_LIBRARY_PATH="$APP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-wayland}"
export QLIM_FONT="$APP/assets/DejaVuSans.ttf"

SYS=/usr/share/alsa/alsa.conf
[ -f "$SYS" ] || SYS="$APP/share/alsa/alsa.conf"
cat > "$C/asound.conf" <<CONF
<$SYS>
pcm_type.pulse { lib "$APP/lib/alsa-lib/libasound_module_pcm_pulse.so" }
ctl_type.pulse { lib "$APP/lib/alsa-lib/libasound_module_ctl_pulse.so" }
pcm.!default { type pulse }
ctl.!default { type pulse }
pcm.pulse { type pulse }
ctl.pulse { type pulse }
CONF
export ALSA_CONFIG_PATH="$C/asound.conf"

# "Open with Q-LiM": the helper prints QLIM_OPEN:<path>; the path is passed to Q-LiM as it is
# (the Content Hub gives a hard link to the original file, so Save writes into the original)
HP=""
if command -v qmlscene >/dev/null 2>&1; then
    qmlscene "$APP/qlim-open.qml" 2>&1 | while IFS= read -r line; do
        case "$line" in
            *QLIM_OPEN:*) p="${line#*QLIM_OPEN:}"
                          printf '%s\n' "$p" > "$HOME/.config/qlim/open_request.tmp" &&
                          mv -f "$HOME/.config/qlim/open_request.tmp" "$HOME/.config/qlim/open_request" ;;
        esac
    done &
    HP=$!
fi

cd "$HOME" 2>/dev/null
"$APP/qlim" "$@" > "$C/qlim-log.txt" 2>&1
RC=$?
pkill -f "$APP/qlim-open.qml" 2>/dev/null
[ -n "$HP" ] && kill "$HP" 2>/dev/null
exit $RC
