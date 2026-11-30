#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# 2.3 Ubuntu Touch: starts Q-LiM from the .click - its own libraries, Wayland (Lomiri/Mir), the sound through
# PulseAudio (ALSA's pulse plugin, shipped in the package), the log in ~/Documents/qlim-log.txt (Beta).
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
# 2.3 test help: what the tablet has for MIDI (a file the Files app can show and send)
mkdir -p "$HOME/Documents" 2>/dev/null
{ echo "== /dev/snd"; ls -l /dev/snd; echo "== cards"; cat /proc/asound/cards; echo "== seq clients";
  cat /proc/asound/seq/clients; echo "== midi"; ls /proc/asound/card*/midi* 2>&1; echo "== groups"; id; } \
  > "$HOME/Documents/qlim-midi-check.txt" 2>&1
exec "$APP/qlim" "$@" > "$HOME/Documents/qlim-log.txt" 2>&1   # (Beta: in Documents, easy to send)
