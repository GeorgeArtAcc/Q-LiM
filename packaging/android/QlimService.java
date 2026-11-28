/* Q-LiM - Copyright (c) 2026 Georgi Stanimirov Ivanov. SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE) */
/* Android: keeps Q-LiM playing with the screen locked or another app on top. A "foreground service" (media playback)
 * with its notification ("Q-LiM - keeps playing ...") and a CPU wake lock; Android then does not stop or slow it.
 * Started by QlimActivity when Q-LiM opens, stopped when it closes. */
package org.libsdl.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;

public class QlimService extends Service {
    private PowerManager.WakeLock lock;

    @Override
    public void onCreate() {
        super.onCreate();
        Notification.Builder b;
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (nm != null)
                nm.createNotificationChannel(new NotificationChannel("qlim", "Q-LiM playing", NotificationManager.IMPORTANCE_LOW));
            b = new Notification.Builder(this, "qlim");
        } else {
            b = new Notification.Builder(this);
        }
        Intent open = new Intent(this, QlimActivity.class);
        open.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent pi = PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE);
        Notification n = b.setContentTitle("Q-LiM")
                          .setContentText("Keeps playing with the screen locked")
                          .setSmallIcon(getApplicationInfo().icon)
                          .setContentIntent(pi)
                          .setOngoing(true)
                          .build();
        try {
            if (Build.VERSION.SDK_INT >= 29) startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
            else startForeground(1, n);
        } catch (Exception e) {
            stopSelf();
            return;
        }
        PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
        if (pm != null) {
            lock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "qlim:audio");
            lock.setReferenceCounted(false);
            lock.acquire();
        }
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) { return START_NOT_STICKY; }

    @Override
    public void onTaskRemoved(Intent rootIntent) { stopSelf(); }

    @Override
    public void onDestroy() {
        if (lock != null && lock.isHeld()) lock.release();
        stopForeground(true);
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) { return null; }
}
