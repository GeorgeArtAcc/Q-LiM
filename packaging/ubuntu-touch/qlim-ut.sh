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
<$C/asound-sinks.conf>
CONF
export ALSA_CONFIG_PATH="$C/asound.conf"
# 2.3: every PulseAudio output (the tablet's speakers, Bluetooth headphones ...) as its own device with a clear
# name - "Tablet speakers (system)", "Bluetooth - <name> (system)". USB cards are left out: Q-LiM uses them
# directly. Looked at again every few seconds (a Bluetooth headset connected later: Audio > Refresh shows it).
PACTL=$(command -v pactl 2>/dev/null || echo "$APP/bin/pactl")
# the tablet's own output: the system's default when that is the tablet's (not USB/Bluetooth), remembered for
# when a USB card becomes the default; else the "primary" one. (2.3 test 26: the first droid sink was silent)
TABF="$C/tablet-sink"
pick_tablet() {
    def=$("$PACTL" get-default-sink 2>/dev/null)
    case "$def" in
        ""|*usb*|*bluez*|*fake*|auto_null) ;;
        *) printf '%s\n' "$def" > "$TABF" ;;
    esac
    [ -s "$TABF" ] && { cat "$TABF"; return; }
    lst=$("$PACTL" list short sinks 2>/dev/null | awk '{print $2}' | grep -v -e usb -e bluez -e auto_null -e fake)
    p=$(printf '%s\n' "$lst" | grep primary | head -1)
    [ -n "$p" ] && echo "$p" || printf '%s\n' "$lst" | head -1
}
gen_sinks() {
    T=$(pick_tablet)
    "$PACTL" list sinks 2>/dev/null | awk -F': ' '/^[ \t]*Name: /{n=$2} /^[ \t]*Description: /{print n "\t" $2}' |
    while IFS="$(printf '\t')" read -r n d; do
        case "$n" in
            auto_null|*.monitor) continue ;;
            alsa_output.usb*|*usb-*) continue ;;
            *bluez*) l="Bluetooth - $d" ;;
            "$T") l="Tablet speakers" ;;
            *primary*|*droid*|sink.*) continue ;;   # the tablet's other internal outputs (silent)
            *) l="$d" ;;
        esac
        l=$(printf '%s' "$l" | tr -d '":,{}[]\\$')
        printf 'pcm."%s (system)" { type pulse; device "%s"; hint { show on; description "%s" } }\n' "$l" "$n" "$l"
    done
}
gen_sinks > "$C/asound-sinks.conf" 2>/dev/null || : > "$C/asound-sinks.conf"
( while sleep 4; do
      gen_sinks > "$C/asound-sinks.new" 2>/dev/null
      cmp -s "$C/asound-sinks.new" "$C/asound-sinks.conf" || mv -f "$C/asound-sinks.new" "$C/asound-sinks.conf"
  done ) &
SW=$!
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
kill "$SW" 2>/dev/null
exit $RC
