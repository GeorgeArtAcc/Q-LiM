#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# Starts Q-LiM on Ubuntu Touch. What it does, in order:
#   1. uses the libraries from this package (Ubuntu Touch has no SDL2, PortAudio ...)
#   2. draws through Wayland (Lomiri)
#   3. sends ALSA sound to PulseAudio (the tablet's sound system), with the ALSA plugin from this package
#   4. starts the small "Open with Q-LiM" helper (qlim-open.qml), which hands files from the Files app to Q-LiM
#   5. lets plugin windows (X11) show through Xwayland; plugins come as their own .click packages
#   6. starts Q-LiM; its messages go to ~/.cache/qlim.georgeartacc/qlim-log.txt (the app's own folder)
# Only shell built-ins are used here (printf, cd, kill): a confined app may not run programs like cat or mkdir.
case "$0" in */*) APP="${0%/*}" ;; *) APP="$PWD" ;; esac
C="$HOME/.cache/qlim.georgeartacc"
export LD_LIBRARY_PATH="$APP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-wayland}"
export QLIM_FONT="$APP/assets/DejaVuSans.ttf"
# plugin windows are X11: Ubuntu Touch shows them through Xwayland (display :0). Q-LiM itself stays on Wayland.
export DISPLAY="${DISPLAY:-:0}"

# ALSA's own setup files: the copy in this package (a confined app may not read /usr/share/alsa)
export ALSA_CONFIG_DIR="$APP/share/alsa"
SYS="$APP/share/alsa/alsa.conf"
P="$APP/lib/alsa-lib"
printf '<%s>\npcm_type.pulse { lib "%s/libasound_module_pcm_pulse.so" }\nctl_type.pulse { lib "%s/libasound_module_ctl_pulse.so" }\npcm.!default { type pulse }\nctl.!default { type pulse }\npcm.pulse { type pulse }\nctl.pulse { type pulse }\n' \
    "$SYS" "$P" "$P" > "$C/asound.conf"
export ALSA_CONFIG_PATH="$C/asound.conf"

# "Open with Q-LiM": the helper prints QLIM_OPEN:<path>; the path goes to Q-LiM as it is (~/.config/qlim/open_request;
# the Content Hub gives a hard link to the original file, so Save writes into the original)
if command -v qmlscene >/dev/null 2>&1; then
    qmlscene "$APP/qlim-open.qml" 2>&1 | while IFS= read -r line; do
        case "$line" in
            *QLIM_OPEN:*) printf '%s\n' "${line#*QLIM_OPEN:}" > "$HOME/.config/qlim/open_request" ;;
        esac
    done &
fi

cd "$HOME" 2>/dev/null
exec "$APP/qlim" "$@" > "$C/qlim-log.txt" 2>&1
