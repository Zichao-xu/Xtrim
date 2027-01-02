// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

package org.axisnetwork.xtrim;

import android.app.*;
import android.content.*;
import android.content.pm.ServiceInfo;
import android.net.VpnService;
import android.os.*;
import android.system.OsConstants;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.util.*;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import org.json.JSONTokener;
import static org.axisnetwork.xtrim.Guard.*;

public final class MeshService extends VpnService {
    static { System.loadLibrary("axis"); }
    private native void runMesh(String home, String invitation, String selected, byte[] founder);
    private static native void stopMesh();

    // Only the main thread owns the lifecycle. No invitation goes into an Intent.
    private static String state = "off", ticket;
    private static boolean create;
    private static MeshService owner;
    private static Map<String, Object> report;
    private final Handler main = new Handler(Looper.getMainLooper());
    private Guard guard;
    private boolean wanted, worker, protectedSession;
    private String pinned;
    static boolean appVisible;
    private static final int EXIT_NOTICE = 2; // the foreground VPN owns 1
    private boolean fault, notified;

    private static String selection(Context context) {
        return prefs(context).getString("exit", "");
    }

    private static boolean joined(Context context) {
        return new File(context.getNoBackupFilesDir(), "network").isFile();
    }

    static Map<String, Object> status(Context context) {
        String mode = mode(context), selected = selection(context);
        boolean purity = PURITY.equals(mode);
        Map<String, Object> value = report == null ? new HashMap<>() : new HashMap<>(report);
        value.put("state", state);
        value.put("saved", joined(context));
        value.put("admin", new File(context.getNoBackupFilesDir(), "admin.vault").isFile());
        value.put("selected", selected);
        value.put("trusted", names(context));
        value.put("guard", !MANUAL.equals(mode));
        value.put("purity", purity);
        value.put("strict", purity && owner != null && owner.protectedSession &&
            selected.equals(owner.pinned) && report != null && state.equals("up"));
        value.put("guardInactive", AUTO.equals(mode) && owner == null);
        return value;
    }

    private static boolean launch(Context context) {
        try {
            context.startForegroundService(new Intent(context, MeshService.class));
            return true;
        } catch (RuntimeException e) { return false; }
    }

    public static final class Boot extends BroadcastReceiver {
        @Override public void onReceive(Context context, Intent intent) {
            if (owner == null && !MANUAL.equals(mode(context))
                && joined(context) && prepare(context) == null) launch(context);
        }
    }

    static String guard(Context context, boolean enabled, List<String> names) {
        if (PURITY.equals(mode(context))) return "purity";
        if (!joined(context)) return "guard";
        for (String name : names)
            if (name == null || name.trim().isEmpty() || name.getBytes(StandardCharsets.UTF_8).length > 32)
                return "guard";
        if ((enabled || owner != null) && !launch(context)) return "guard";
        prefs(context).edit().putString("mode", enabled ? AUTO : MANUAL)
            .putString("wifi", new JSONArray(names).toString()).apply();
        return null;
    }

    static String connect(Context context, String invite, String selected, boolean purity, boolean found) {
        if (!MANUAL.equals(mode(context))) return "automatic";
        if (!state.equals("off")) return "busy";
        if (purity && (!joined(context) || selected == null || selected.isEmpty())) return "purity";
        if (selected != null && !selected.isEmpty() && !selected.matches("[0-9a-f]{64}"))
            return "androidStart";
        if (!launch(context)) return "androidStart";
        if (selected != null)
            prefs(context).edit().putString("exit", selected).putString("mode", purity ? PURITY : MANUAL).apply();
        ticket = invite;
        create = found;
        state = "starting";
        return null;
    }

    static String stop(Context context, boolean leavePurity) {
        if (leavePurity) {
            if (!PURITY.equals(mode(context))) return "guard";
            prefs(context).edit().putString("mode", MANUAL).apply();
        } else if (!MANUAL.equals(mode(context))) return "automatic";
        ticket = null;
        if (owner != null) owner.shutdown();
        else state = "off";
        return null;
    }

    private PendingIntent openApp() {
        return PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class),
            PendingIntent.FLAG_IMMUTABLE);
    }

    private void clearFault() {
        fault = notified = false;
        try { getSystemService(NotificationManager.class).cancel(EXIT_NOTICE); }
        catch (RuntimeException ignored) {}
    }

    // Main thread only. Unknown and checking do not end an existing incident.
    private void exitStatus(List<Map<String, Object>> snapshot) {
        Object internet = null;
        if (pinned != null && !pinned.isEmpty()) {
            for (var peer : snapshot)
                if (pinned.equals(peer.get("exitId"))) internet = peer.get("internet");
        }
        if (internet == null || "online".equals(internet)) {
            if (fault) clearFault();
            return;
        }
        if (fault || !"offline".equals(internet)) return;
        fault = true;
        if (appVisible) return;
        try {
            NotificationManager manager = getSystemService(NotificationManager.class);
            if (!manager.areNotificationsEnabled()) return;
            String channel = "exit";
            manager.createNotificationChannel(new NotificationChannel(channel, "出口提醒",
                NotificationManager.IMPORTANCE_DEFAULT));
            if (manager.getNotificationChannel(channel).getImportance() == NotificationManager.IMPORTANCE_NONE) return;
            manager.notify(EXIT_NOTICE, new Notification.Builder(this, channel)
                .setSmallIcon(R.drawable.vpn).setContentTitle("Xtrim")
                .setContentText("当前出口暂时无法上网，点按查看连接状态。")
                .setContentIntent(openApp()).setAutoCancel(true).build());
            notified = true;
        } catch (RuntimeException ignored) {} // The dashboard remains available.
    }

    @Override public void onCreate() {
        super.onCreate();
        clearFault(); // A previous service process may have ended without teardown.
    }

    private void foreground(boolean wifi) {
        String channel = "mesh";
        getSystemService(NotificationManager.class).createNotificationChannel(
            new NotificationChannel(channel, "VPN", NotificationManager.IMPORTANCE_LOW));
        Notification notification = new Notification.Builder(this, channel)
            .setSmallIcon(R.drawable.vpn).setContentTitle("Xtrim VPN")
            .setContentText("点按查看连接状态和设置").setContentIntent(openApp()).setOngoing(true).build();
        if (Build.VERSION.SDK_INT < 29) {
            startForeground(1, notification);
            return;
        }
        int vpn = Build.VERSION.SDK_INT >= 34 ? ServiceInfo.FOREGROUND_SERVICE_TYPE_SYSTEM_EXEMPTED : 0;
        // Reboot or a revoked permission may prevent location access. Unknown networks stay protected.
        if (wifi) {
            try {
                startForeground(1, notification, vpn | ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION);
                return;
            } catch (SecurityException ignored) {}
        }
        startForeground(1, notification, vpn);
    }

    @Override public int onStartCommand(Intent intent, int flags, int id) {
        String mode = mode(this);
        boolean managed = !MANUAL.equals(mode);
        try {
            if (prepare(this) != null || (!managed && state.equals("off") && owner == null)) {
                shutdown();
                return START_NOT_STICKY;
            }
            List<String> names = AUTO.equals(mode) ? names(this) : Collections.emptyList();
            foreground(!names.isEmpty());
            owner = this;
            if (guard == null) guard = new Guard(this);
            if (managed) guard.watch(names, main);
            else {
                guard.close();
                // Turning off guard restores manual control without changing a live tunnel.
                if (state.equals("off")) shutdown();
                else setWanted(!state.equals("stopping"));
            }
            return managed ? START_STICKY : START_NOT_STICKY;
        } catch (RuntimeException e) {
            shutdown();
            return START_NOT_STICKY;
        }
    }

    void setWanted(boolean connect) {
        wanted = connect;
        if (!connect) {
            if (fault) clearFault();
            if (worker && !state.equals("stopping")) {
                state = "stopping";
                report = null;
                stopMesh();
            } else if (!worker) state = "off";
            return;
        }
        if (worker) return;
        worker = true;
        state = "starting";
        protectedSession = PURITY.equals(mode(this));
        pinned = selection(this);
        String home = getNoBackupFilesDir().getAbsolutePath();
        String invitation = ticket;
        ticket = null;
        boolean found = create;
        create = false;
        new Thread(() -> {
            try { runMesh(home, invitation, pinned.isEmpty() ? null : pinned, found ? Invitation.deviceKey() : null); }
            finally { main.post(this::finished); }
        }, "AXIS").start();
    }

    private void finished() {
        Invitation.withdraw();
        if (fault) clearFault();
        boolean restart = wanted && state.equals("stopping");
        worker = false;
        state = "off";
        report = null;
        if (restart) setWanted(true);
        else if (MANUAL.equals(mode(this)) || wanted || guard == null) shutdown();
    }

    private void shutdown() {
        if (guard != null) guard.close();
        guard = null;
        ticket = null;
        setWanted(false);
        if (!worker) {
            if (owner == this) owner = null;
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        }
    }

    @Override public void onRevoke() { main.post(() -> { if (owner == this) shutdown(); }); }
    @Override public void onDestroy() {
        if (owner == this) shutdown();
        super.onDestroy();
    }

    // The C worker polls the detached TUN directly. Xtrim's transport must stay outside its own routes.
    private int establish(String local, String[] routes, String dns, int mtu) {
        try {
            if (protectedSession && (dns == null || pinned.isEmpty())) return -1;
            Builder vpn = new Builder().setSession("Xtrim").setMtu(mtu).addAddress(local, 32)
                .addDisallowedApplication(getPackageName());
            // Android blocks an unconfigured address family unless explicitly allowed.
            if (!protectedSession) vpn.allowFamily(OsConstants.AF_INET6);
            for (String route : routes) {
                if (route == null) continue;
                String[] part = route.split("/");
                vpn.addRoute(part[0], part.length > 1 ? Integer.parseInt(part[1]) : 32);
            }
            if (dns != null) vpn.addRoute("0.0.0.0", 0).addDnsServer(dns);
            try (ParcelFileDescriptor tun = vpn.establish()) {
                return tun == null ? -1 : tun.detachFd();
            }
        } catch (Exception e) {
            return -1;
        }
    }

    // Convert the core's flat object to Java scalars and null for Flutter's standard codec.
    private static Map<String, Object> exitMetrics(String json) {
        if (json == null || json.isEmpty()) return null;
        try {
            JSONTokener input = new JSONTokener(json);
            JSONObject object = new JSONObject(input);
            if (input.nextClean() != 0 || object.length() == 0) return null;
            Map<String, Object> metrics = new HashMap<>();
            for (Iterator<String> keys = object.keys(); keys.hasNext();) {
                String key = keys.next();
                Object value = object.get(key);
                if (value == JSONObject.NULL) value = null;
                else if (!(value instanceof String || value instanceof Number || value instanceof Boolean)) return null;
                metrics.put(key, value);
            }
            return metrics;
        } catch (JSONException ignored) { return null; }
    }

    private List<Map<String, Object>> peers = new ArrayList<>();
    private void peer(String ip, String name, int latency, String exit, String subnet, boolean local,
                      String path, String internet, String connection, String metricsJson) {
        Map<String, Object> item = new HashMap<>();
        item.put("ip", ip);
        item.put("name", name);
        item.put("active", latency != 0);
        if (path != null) item.put("path", path);
        if (connection != null) item.put("connection", connection);
        if (internet != null) item.put("internet", internet);
        Map<String, Object> metrics = exitMetrics(metricsJson);
        if (metrics != null) item.put("exitMetrics", metrics);
        if (latency > 0) item.put("rtt", latency);
        if (exit != null) item.put("exitId", exit);
        if (subnet != null) {
            item.put("subnet", subnet);
            item.put("subnetLocal", local);
        }
        peers.add(item);
    }

    private void snapshot(String ip, String version, long rx, long tx) {
        Map<String, Object> value = new HashMap<>();
        value.put("ip", ip);
        value.put("core", version);
        value.put("rx", rx);
        value.put("tx", tx);
        value.put("time", SystemClock.elapsedRealtime() / 1000.0);
        var snapshot = peers;
        value.put("peers", snapshot);
        peers = new ArrayList<>();
        main.post(() -> {
            if (owner != this || state.equals("stopping")) return;
            exitStatus(snapshot);
            if (notified) value.put("notifiedExit", pinned);
            report = value;
            state = "up";
        });
    }
}
