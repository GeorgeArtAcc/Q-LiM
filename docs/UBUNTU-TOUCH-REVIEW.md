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

The package is **unconfined**. Q-LiM is a tool for live performance with USB audio interfaces and USB MIDI
controllers. Both need the ALSA devices in `/dev/snd/` (Ubuntu Touch has no ALSA sequencer, so MIDI is read from the
raw devices `/dev/snd/midiC*D*`). The confined template of Ubuntu Touch has explicit `deny /dev/snd/` rules, and in
AppArmor a deny always wins over `read_path` / `write_path` - this was tested on the device (Q-LiM 2.3.0.40): with a
confined package only the tablet's own sound and the Music folder work, no USB audio and no MIDI.

What Q-LiM uses:

| What | Why | Code |
| --- | --- | --- |
| `/dev/snd/` (ALSA `hw:` devices, raw MIDI) | USB audio interfaces, USB MIDI controllers | `src/audio.c`, `src/midi.cpp` (`QLIM_RAWMIDI`) |
| PulseAudio (through ALSA's pulse plugin in the package) | the tablet's own speakers and headphones | `packaging/ubuntu-touch/qlim-ut.sh`, `src/audio.c` |
| Home, Music, Documents, Downloads, the SD card | opening sounds and projects, saving | `src/dialogs_inapp.c`, `src/project.c` |
| `~/qlim/`, `~/.config/qlim/` | projects and settings (the same as on the desktop) | `src/project.c`, `src/main.c` |
| `~/.cache/qlim.georgeartacc/` | the log and the ALSA setup file | `packaging/ubuntu-touch/qlim-ut.sh` |
| Content Hub | "Open with Q-LiM" from the Files app | `qlim-open.qml`, `qlim-ut.sh` |

Q-LiM does not use the network, does not run anything in the background after it is closed, does not read other
apps' data, and the launcher runs no other programs (shell built-ins only).

## Where to get it

The Ubuntu Touch package is published in the GitHub releases of Q-LiM, not in the OpenStore.
