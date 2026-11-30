// Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
// 2.3 Ubuntu Touch: "Open with Q-LiM" from the Files app. Ubuntu Touch hands files to apps through its
// Content Hub; this small invisible helper (started next to Q-LiM by qlim-ut.sh) takes them and prints
// "QLIM_OPEN:<path>" - the launcher finds the original file (or keeps a copy) and passes it to Q-LiM
// (~/.config/qlim/open_request).
import QtQuick 2.12
import QtQuick.Window 2.2
import Lomiri.Content 1.3

Window {
    visible: false
    Connections {
        target: ContentHub
        onImportRequested: {
            for (var i = 0; i < transfer.items.length; ++i) {
                var u = transfer.items[i].url.toString();
                if (u.indexOf("file://") === 0) u = u.substring(7);
                console.log("QLIM_OPEN:" + decodeURIComponent(u));
            }
            done.transfer = transfer;      // the launcher copies the files first: "finalize" deletes them
            done.restart();
        }
    }
    Timer {
        id: done
        property var transfer: null
        interval: 8000
        onTriggered: if (transfer) { transfer.finalize(); transfer = null; }
    }
}
