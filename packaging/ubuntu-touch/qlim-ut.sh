#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# 2.3 Ubuntu Touch: starts Q-LiM from the .click - its own libraries, Wayland (Lomiri/Mir), the sound through
# PulseAudio (ALSA's pulse plugin, shipped in the package), the log in ~/.cache/qlim.georgeartacc/qlim.log.
APP=$(dirname "$(readlink -f "$0")")
export LD_LIBRARY_PATH="$APP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-wayland}"
export QLIM_FONT="$APP/assets/DejaVuSans.ttf"
C="$HOME/.cache/qlim.georgeartacc"
mkdir -p "$C"
# ALSA -> PulseAudio (Ubuntu Touch plays everything through PulseAudio)
SYS=/usr/share/alsa/alsa.conf
[ -f "$APP/share/alsa/alsa.conf" ] && [ ! -f "$SYS" ] && SYS="$APP/share/alsa/alsa.conf"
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
cd "$HOME" 2>/dev/null
exec "$APP/qlim" "$@" > "$C/qlim.log" 2>&1
