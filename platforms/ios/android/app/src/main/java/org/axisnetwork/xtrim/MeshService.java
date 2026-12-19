package org.axisnetwork.xtrim;

import android.app.*;
import android.content.Context;
import android.content.Intent;
import android.net.VpnService;
import android.os.*;
import android.system.OsConstants;
import java.io.File;
import java.util.*;

public final class MeshService extends VpnService {
    static { System.loadLibrary("axis"); }
    private native void runMesh(String home, String invitation, String selected);
    private static native void stopMesh();

    // One process and one worker. Only the main thread changes the lifecycle.
    // Keep invitations out of intents, saved state, preferences and notifications.
    private static String state = "off", ticket;
    private static MeshService owner;
    private static Map<String, Object> report;
    private final Handler main = new Handler(Looper.getMainLooper());

    private static String selection(Context context) {
        return context.getSharedPreferences("mesh", MODE_PRIVATE).getString("exit", "");
    }

    static Map<String, Object> status(Context context) {
        Map<String, Object> value = report == null ? new HashMap<>() : new HashMap<>(report);
        value.put("state", state);
        value.put("saved", new File(context.getNoBackupFilesDir(), "network").isFile());
        value.put("selected", selection(context));
        return value;
    }

    static String connect(Context context, String invite, String selected) {
        if (!state.equals("off")) return "busy";
        if (selected != null && !selected.isEmpty() && !selected.matches("[0-9a-f]{64}"))
            return "androidStart";
        try {
            context.startForegroundService(new Intent(context, MeshService.class));
            if (selected != null)
                context.getSharedPreferences("mesh", MODE_PRIVATE).edit().putString("exit", selected).apply();
            ticket = invite;
            state = "starting";
            return null;
        } catch (RuntimeException e) {
            return "androidStart";
        }
    }

    static void disconnect() {
        if (state.equals("off") || state.equals("stopping")) return;
        state = "stopping";
        report = null;
        ticket = null;
        if (owner != null) stopMesh();
    }

    @Override public int onStartCommand(Intent intent, int flags, int id) {
        if (owner != null) return START_NOT_STICKY;
        String invitation = ticket;
        ticket = null;
        try {
            if (!state.equals("starting") || prepare(this) != null) {
                finishSession();
                return START_NOT_STICKY;
            }
            String channel = "mesh";
            getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(channel, "VPN", NotificationManager.IMPORTANCE_LOW));
            PendingIntent open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
                PendingIntent.FLAG_IMMUTABLE);
            startForeground(1, new Notification.Builder(this, channel)
                .setSmallIcon(R.drawable.vpn).setContentTitle("Xtrim VPN")
                .setContentText("点按查看连接状态或断开").setContentIntent(open).setOngoing(true).build());
            String home = getNoBackupFilesDir().getAbsolutePath();
            String exit = selection(this);
            owner = this;
            new Thread(() -> {
                try { runMesh(home, invitation, exit.isEmpty() ? null : exit); }
                finally { main.post(this::finishSession); }
            }, "AXIS").start();
        } catch (RuntimeException e) {
            finishSession();
        }
        return START_NOT_STICKY;
    }

    private void finishSession() {
        owner = null;
        report = null;
        state = "off";
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    @Override public void onRevoke() { main.post(() -> { if (owner == this) disconnect(); }); }
    @Override public void onDestroy() {
        if (owner == this) disconnect();
        super.onDestroy();
    }

    // Called on the Mesh worker. The native poll loop owns the detached fd.
    private int establish(String local, String[] peers, String dns, int mtu) {
        try {
            Builder vpn = new Builder().setSession("Xtrim").setMtu(mtu).addAddress(local, 32)
                .allowFamily(OsConstants.AF_INET6).addDisallowedApplication(getPackageName());
            for (String ip : peers) vpn.addRoute(ip, 32);
            if (dns != null) vpn.addRoute("0.0.0.0", 0).addDnsServer(dns);
            try (ParcelFileDescriptor tun = vpn.establish()) {
                return tun == null ? -1 : tun.detachFd();
            }
        } catch (Exception e) {
            return -1;
        }
    }

    private List<Map<String, Object>> peers = new ArrayList<>();
    private void peer(String ip, String name, int latency, String exit) {
        Map<String, Object> item = new HashMap<>();
        item.put("ip", ip);
        item.put("name", name);
        item.put("active", latency != 0);
        if (latency > 0) item.put("rtt", latency);
        if (exit != null) item.put("exitId", exit);
        peers.add(item);
    }

    private void snapshot(String ip, String version, long rx, long tx) {
        Map<String, Object> value = new HashMap<>();
        value.put("ip", ip);
        value.put("core", version);
        value.put("rx", rx);
        value.put("tx", tx);
        value.put("time", SystemClock.elapsedRealtime() / 1000.0);
        value.put("peers", peers);
        peers = new ArrayList<>();
        main.post(() -> {
            if (owner != this || state.equals("stopping")) return;
            report = value;
            state = "up";
        });
    }
}
