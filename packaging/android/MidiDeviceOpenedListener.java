/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android MIDI: RtMidi's Android part (RtMidi.cpp, __AMIDI__) opens a device through Java's MidiManager and needs
 * this listener under exactly this name: when Android has opened the device it hands it to RtMidi's C++ side. */
package com.yellowlab.rtmidi;

import android.media.midi.MidiDevice;
import android.media.midi.MidiManager;

public class MidiDeviceOpenedListener implements MidiManager.OnDeviceOpenedListener {
    private final long targetPtr;
    private final boolean isOutput;

    public MidiDeviceOpenedListener(long targetPtr, boolean isOutput) {
        this.targetPtr = targetPtr;
        this.isOutput = isOutput;
    }

    @Override
    public void onDeviceOpened(MidiDevice device) {
        midiDeviceOpened(device, targetPtr, isOutput);
    }

    private static native void midiDeviceOpened(MidiDevice device, long targetPtr, boolean isOutput);
}
