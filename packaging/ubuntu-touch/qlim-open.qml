// Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE)
// "Open with Q-LiM" from the Files app. Ubuntu Touch hands files to apps through its Content Hub; this small
// invisible helper (started next to Q-LiM by qlim-ut.sh) receives them and prints "QLIM_OPEN:<path>" for each one.
// The transfer is not finalized: finalize() would delete the received file (a hard link to the original), and
// Q-LiM keeps working with it after it is opened (Save writes back into it).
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
        }
    }
}
