#!/bin/sh
# Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
# 2.3 Ubuntu Touch: starts Q-LiM from the .click - its own libraries, Wayland (Lomiri/Mir), the sound through
# PulseAudio (ALSA's pulse plugin, shipped in the package), the log in ~/Documents/qlim-log.txt (Beta).
APP=$(dirname "$(readlink -f "$0")")
export LD_LIBRARY_PATH="$APP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-wayland}"
export QLIM_FONT="$APP/assets/DejaVuSans.ttf"
# 2.3: the plugin that comes with the package (Dragonfly Reverb) + the user's own in the usual places
export CLAP_PATH="$APP/plugins/clap${CLAP_PATH:+:$CLAP_PATH}"
export VST3_PATH="$APP/plugins/vst3${VST3_PATH:+:$VST3_PATH}"
# plugin windows are X11: Ubuntu Touch 24.04 shows X11 windows through Xwayland (display :0). Q-LiM itself stays
# on Wayland (SDL_VIDEODRIVER above); only the plugin windows use this.
export DISPLAY="${DISPLAY:-:0}"
{ echo "== X11 for plugin windows"; echo "DISPLAY=$DISPLAY"; ls -la /tmp/.X11-unix 2>&1; command -v Xwayland; } \
  > "$C/x11-check.txt" 2>&1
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
# (2.3: the PulseAudio outputs as separate named devices were tried and taken out again - the tablet's sound
#  (Android under PulseAudio) locked up with them; "default" is what the system itself chooses)
rm -f "$C/asound-sinks.conf" "$C/asound-sinks.new" "$C/tablet-sink"
cd "$HOME" 2>/dev/null
# 2.3 test help: what the tablet has for MIDI (a file the Files app can show and send)
mkdir -p "$HOME/Documents" 2>/dev/null
{ echo "== /dev/snd"; ls -l /dev/snd; echo "== cards"; cat /proc/asound/cards; echo "== seq clients";
  cat /proc/asound/seq/clients; echo "== midi"; ls /proc/asound/card*/midi* 2>&1; echo "== groups"; id;
  echo "== usb"; for d in /sys/bus/usb/devices/*; do [ -f "$d/product" ] && echo "$(basename "$d"): $(cat "$d/product") [class $(cat "$d/bDeviceClass" 2>/dev/null)]"; done;
  ls -l /dev/bus/usb/*/* 2>&1 | head -20; echo "== qmlscene"; command -v qmlscene; } \
  > "$HOME/Documents/qlim-midi-check.txt" 2>&1
LOG="$HOME/Documents/qlim-log.txt"                   # (Beta: in Documents, easy to send)
# "Open with Q-LiM" (the Files app): the Content Hub helper passes the files on to Q-LiM
mkdir -p "$HOME/.config/qlim"
HP=""
if command -v qmlscene >/dev/null 2>&1; then
    qmlscene "$APP/qlim-open.qml" 2>&1 | while IFS= read -r line; do
        case "$line" in
            *QLIM_OPEN:*) p="${line#*QLIM_OPEN:}"
                          # the Content Hub gives only a copy (deleted soon): the same file in the home folder
                          # is the real one (its sounds, Save in place); else a lasting copy in Documents/Q-LiM
                          n=$(basename "$p"); real=""
                          for f in $(find "$HOME" -xdev \( -path "$HOME/.cache" -o -path "$HOME/.local" \
                                     -o -path "$HOME/.config" \) -prune -o -type f -name "*.limproject" -print 2>/dev/null \
                                     | tr ' ' '\001'); do
                              f=$(printf '%s' "$f" | tr '\001' ' ')
                              [ "$(basename "$f")" = "$n" ] && cmp -s "$f" "$p" && { real="$f"; break; }
                          done
                          if [ -z "$real" ]; then
                              mkdir -p "$HOME/Documents/Q-LiM" && cp -f "$p" "$HOME/Documents/Q-LiM/$n" &&
                                  real="$HOME/Documents/Q-LiM/$n"
                          fi
                          [ -n "$real" ] && p="$real"
                          printf '%s\n' "$p" > "$HOME/.config/qlim/open_request.tmp" &&
                          mv -f "$HOME/.config/qlim/open_request.tmp" "$HOME/.config/qlim/open_request"
                          echo "open-with: $p" >> "$C/open-with.log" ;;
            *) echo "$line" >> "$C/open-with.log" ;;
        esac
    done &
    HP=$!
else
    echo "open-with: no qmlscene on this system" > "$C/open-with.log"
fi
"$APP/qlim" "$@" > "$LOG" 2>&1
RC=$?
pkill -f "$APP/qlim-open.qml" 2>/dev/null
[ -n "$HP" ] && kill "$HP" 2>/dev/null
exit $RC
