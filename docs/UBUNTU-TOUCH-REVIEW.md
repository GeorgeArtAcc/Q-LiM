# Q-LiM on Ubuntu Touch - permissions and what uses them

This page is for reviewers and for anyone who wants to know what the Ubuntu Touch package of Q-LiM may touch on the
device, and which code needs it. The package is confined (no "unconfined" template).

## The package

| File | What it is |
| --- | --- |
| `packaging/ubuntu-touch/qlim.apparmor` | the permissions (below) |
| `packaging/ubuntu-touch/qlim-ut.sh` | the launcher: library path, Wayland, ALSA -> PulseAudio, the "Open with" helper, the log |
| `packaging/ubuntu-touch/qlim-open.qml` | invisible Content Hub helper: receives files from "Open with Q-LiM" and prints their paths |
| `packaging/ubuntu-touch/qlim-content.json` | Content Hub: Q-LiM can receive files |
| `packaging/ubuntu-touch/build-click.sh` | builds the .click (arm64, Ubuntu Touch 24.04-2.x) |

Code that exists only on Ubuntu Touch is inside `#ifdef QLIM_UBUNTU_TOUCH` (the desktop builds do not have it).

## Permissions

| Permission | Why | Code |
| --- | --- | --- |
| `audio` | playing sound through PulseAudio | `src/audio.c` (PortAudio, ALSA "pulse" device) |
| `microphone` | recording (the Rec button on a channel) | `src/audio.c` |
| `content_exchange`, `content_exchange_source` | "Open with Q-LiM" from the Files app; sharing exported audio | `qlim-open.qml`, `qlim-ut.sh` |
| `music_files`, `document_files` | opening sounds and projects from Music and Documents in Q-LiM's own Open / Save windows | `src/dialogs_inapp.c` |
| read/write `/dev/snd/`, read `/proc/asound/`, `/sys/class/sound/`, `/sys/devices/`, `/run/udev/data/` | USB audio interfaces (low latency, more than 2 channels) and USB MIDI controllers. Ubuntu Touch has no ALSA sequencer, so MIDI is read from the raw devices `/dev/snd/midiC*D*`. No policy group gives this. | `src/audio.c` (ALSA `hw:` devices), `src/midi.cpp` (`QLIM_RAWMIDI`: `raw_list()`, `raw_reader()`) |
| read `/media/phablet/` | sounds on the SD card | `src/dialogs_inapp.c` |
| write `~/qlim/`, `~/.config/qlim/` | Q-LiM's projects folder and settings (the same folders as on the desktop) | `src/project.c`, `src/main.c` |
| write `~/Downloads/` | opening downloaded sounds, saving exports there | `src/dialogs_inapp.c` |

Q-LiM does not use the network, does not run anything in the background after it is closed, and does not read
other apps' data.

## Status

The paths above are being tested on a Lenovo Tab M10 HD (2nd Gen) with Ubuntu Touch 24.04-2.x. The list will be
made smaller where the test shows a path is not needed. A version without the USB parts (only the policy groups
`audio`, `microphone`, `content_exchange`, `content_exchange_source`) is planned for the OpenStore.
