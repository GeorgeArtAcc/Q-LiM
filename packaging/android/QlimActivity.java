/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: SDL's activity plus what Q-LiM needs from Android itself - the system's file windows (Open, Save,
 * choose a folder), a text question, the "All files access" permission and the list of audio devices. The C side (src/android/
 * dialogs_android.c) calls the static methods from its own thread and waits for nativeDialogDone(). */
package org.libsdl.app;

import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.widget.EditText;

public class QlimActivity extends SDLActivity {
    private static final int REQ_FILE = 7301;
    private static int sMode;               /* 0 open, 1 save, 2 folder */
    private static boolean sWaitPermission;

    /* result: a path, "" = cancelled, "?" = a place Q-LiM cannot read as a file (e.g. "Recent", cloud) */
    public static native void nativeDialogDone(String result);

    private static QlimActivity me() { return (QlimActivity) mSingleton; }

    public static void fileDialog(final int mode, final String mime, final String name) {
        final QlimActivity a = me();
        if (a == null) { nativeDialogDone(""); return; }
        a.runOnUiThread(new Runnable() { public void run() {
            sMode = mode;
            Intent i;
            if (mode == 2) {
                i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            } else {
                i = new Intent(mode == 0 ? Intent.ACTION_OPEN_DOCUMENT : Intent.ACTION_CREATE_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType(mime != null && mime.length() > 0 ? mime : "*/*");
                if (mode == 1 && name != null) i.putExtra(Intent.EXTRA_TITLE, name);
            }
            try { a.startActivityForResult(i, REQ_FILE); }
            catch (Exception e) { nativeDialogDone(""); }
        }});
    }

    public static void textDialog(final String title, final String prompt, final String initial) {
        final QlimActivity a = me();
        if (a == null) { nativeDialogDone(""); return; }
        a.runOnUiThread(new Runnable() { public void run() {
            final EditText ed = new EditText(a);
            ed.setSingleLine(true);
            if (initial != null) { ed.setText(initial); ed.selectAll(); }
            final boolean[] done = { false };
            AlertDialog d = new AlertDialog.Builder(a)
                .setTitle(title).setMessage(prompt).setView(ed)
                .setPositiveButton("OK", (dlg, w) -> { if (!done[0]) { done[0] = true; nativeDialogDone(ed.getText().toString()); } })
                .setNegativeButton("Cancel", (dlg, w) -> { if (!done[0]) { done[0] = true; nativeDialogDone(""); } })
                .create();
            d.setOnDismissListener(dlg -> { if (!done[0]) { done[0] = true; nativeDialogDone(""); } });
            d.show();
        }});
    }

    /* the audio devices for src/android/pa_android.c: "O|id|type|max channels|rate|product" (outputs) and "I|..." */
    public static String[] audioDevices() {
        final QlimActivity a = me();
        if (a == null) return new String[0];
        AudioManager am = (AudioManager) a.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) return new String[0];
        java.util.ArrayList<String> list = new java.util.ArrayList<String>();
        for (int dir = 0; dir < 2; ++dir) {
            AudioDeviceInfo[] ds = am.getDevices(dir == 0 ? AudioManager.GET_DEVICES_OUTPUTS : AudioManager.GET_DEVICES_INPUTS);
            if (ds == null) continue;
            for (AudioDeviceInfo d : ds) {
                int maxc = 0;
                int[] cc = d.getChannelCounts();
                if (cc != null) for (int c : cc) if (c > maxc) maxc = c;
                int rate = 0;
                int[] sr = d.getSampleRates();
                if (sr != null) for (int r : sr) if (r == 48000 || rate == 0) rate = r;
                CharSequence pn = d.getProductName();
                String name = pn != null ? pn.toString().replace('|', '/').replace('\n', ' ') : "";
                list.add((dir == 0 ? "O" : "I") + "|" + d.getId() + "|" + d.getType() + "|" + maxc + "|" + rate + "|" + name);
            }
        }
        return list.toArray(new String[0]);
    }

    public static boolean hasAllFiles() {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return true;
    }

    /* opens Android's "All files access" page for Q-LiM; nativeDialogDone("") comes when the user is back */
    public static void askAllFiles() {
        final QlimActivity a = me();
        if (a == null || Build.VERSION.SDK_INT < 30) { nativeDialogDone(""); return; }
        a.runOnUiThread(new Runnable() { public void run() {
            sWaitPermission = true;
            try {
                a.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                           Uri.parse("package:" + a.getPackageName())));
            } catch (Exception e) {
                try { a.startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); }
                catch (Exception e2) { sWaitPermission = false; nativeDialogDone(""); }
            }
        }});
    }

    /* keeps playing with the screen locked (QlimService) */
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        try {
            Intent svc = new Intent(this, QlimService.class);
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc); else startService(svc);
        } catch (Exception e) { }
    }

    @Override
    protected void onDestroy() {
        try { stopService(new Intent(this, QlimService.class)); } catch (Exception e) { }
        super.onDestroy();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (sWaitPermission) { sWaitPermission = false; nativeDialogDone(""); }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        if (req != REQ_FILE) { super.onActivityResult(req, res, data); return; }
        if (res != RESULT_OK || data == null || data.getData() == null) { nativeDialogDone(""); return; }
        String p = toPath(data.getData(), sMode == 2);
        nativeDialogDone(p != null ? p : "?");
    }

    /* the phone's own storage and SD cards give real paths (Q-LiM reads them with "All files access") */
    private static String toPath(Uri u, boolean tree) {
        try {
            String auth = u.getAuthority();
            String id = tree ? DocumentsContract.getTreeDocumentId(u) : DocumentsContract.getDocumentId(u);
            if ("com.android.externalstorage.documents".equals(auth)) {
                int c = id.indexOf(':');
                String vol = c >= 0 ? id.substring(0, c) : id, rest = c >= 0 ? id.substring(c + 1) : "";
                String base = "primary".equalsIgnoreCase(vol) ? Environment.getExternalStorageDirectory().getPath()
                                                               : "/storage/" + vol;
                return rest.length() > 0 ? base + "/" + rest : base;
            }
            if ("com.android.providers.downloads.documents".equals(auth) && id.startsWith("raw:"))
                return id.substring(4);
        } catch (Exception e) { }
        return null;
    }
}
