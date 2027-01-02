// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

package org.axisnetwork.xtrim;

import android.Manifest;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.location.LocationManager;
import android.net.VpnService;
import android.os.Build;
import io.flutter.embedding.android.FlutterActivity;
import io.flutter.embedding.engine.FlutterEngine;
import io.flutter.plugin.common.MethodCall;
import io.flutter.plugin.common.MethodChannel;
import java.util.List;

public final class MainActivity extends FlutterActivity {
    private static final int VPN = 1, WIFI = 2, ALERTS = 3;
    private MethodChannel.Result pending;
    private MethodCall request;

    @Override protected void onResume() {
        super.onResume();
        MeshService.appVisible = true;
    }

    @Override protected void onPause() {
        MeshService.appVisible = false;
        super.onPause();
    }

    // Ask only after a user-selected exit is active, independently of VPN consent.
    private void requestAlerts() {
        if (!MeshService.appVisible || pending != null || Build.VERSION.SDK_INT < 33) return;
        var prefs = Guard.prefs(this);
        if (prefs.getBoolean("askedExitAlerts", false) ||
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) return;
        prefs.edit().putBoolean("askedExitAlerts", true).apply();
        try { requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, ALERTS); }
        catch (RuntimeException ignored) {} // Notification support must never gate the VPN.
    }

    @Override public List<String> getDartEntrypointArgs() {
        int mode = getResources().getConfiguration().uiMode & Configuration.UI_MODE_TYPE_MASK;
        return mode == Configuration.UI_MODE_TYPE_TELEVISION ||
            getPackageManager().hasSystemFeature(PackageManager.FEATURE_LEANBACK)
            ? java.util.Collections.singletonList("tv") : null;
    }

    @Override public void configureFlutterEngine(FlutterEngine engine) {
        super.configureFlutterEngine(engine);
        Background.register(engine);
        new MethodChannel(engine.getDartExecutor().getBinaryMessenger(), "xtrim/look")
            .setMethodCallHandler((call, reply) -> {
                android.content.SharedPreferences prefs = getPreferences(MODE_PRIVATE);
                if (call.method.equals("background")) {
                    if ("original".equals(call.arguments) || Background.supports(call.arguments))
                        prefs.edit().putString("background", (String) call.arguments).apply();
                    String name = prefs.getString("background", "original");
                    reply.success(Background.supports(name) ? name : "original");
                    return;
                }
                if (call.arguments instanceof Boolean)
                    prefs.edit().putBoolean("plainLook", (Boolean) call.arguments).apply();
                reply.success(prefs.getBoolean("plainLook", false));
            });
        new MethodChannel(engine.getDartExecutor().getBinaryMessenger(), "xtrim/mesh")
            .setMethodCallHandler((call, reply) -> {
                if (call.method.equals("status")) {
                    var status = MeshService.status(this);
                    reply.success(status);
                    if ("up".equals(status.get("state")) && !"".equals(status.get("selected"))) requestAlerts();
                    return;
                }
                switch (call.method) {
                    case "invite":
                        if (!"up".equals(MeshService.status(this).get("state"))) reply.error("invite", null, null);
                        else {
                            Invitation.start(this, (int) call.arguments);
                            reply.success(null);
                        }
                        return;
                    case "invitation": reply.success(Invitation.status()); return;
                    case "withdraw": Invitation.withdraw(); reply.success(null); return;
                }
                if (pending != null) {
                    reply.error("busy", null, null);
                    return;
                }
                pending = reply;
                request = call;
                switch (call.method) {
                    case "endPurity":
                    case "stop":
                        finishRequest(MeshService.stop(this, call.method.equals("endPurity")));
                        break;
                    case "guard":
                        List<String> names = call.argument("trusted");
                        if (names == null) { finishRequest("guard"); return; }
                        if (!Boolean.TRUE.equals(call.argument("enabled"))) {
                            finishRequest(MeshService.guard(this, false, names));
                            return;
                        }
                        if (!names.isEmpty()) {
                            if (!getSystemService(LocationManager.class).isLocationEnabled()) {
                                finishRequest("wifiLocation");
                                return;
                            }
                            if (!canReadWifi()) {
                                requestPermissions(new String[]{Manifest.permission.ACCESS_COARSE_LOCATION,
                                    Manifest.permission.ACCESS_FINE_LOCATION}, WIFI);
                                return;
                            }
                        }
                        prepareVpn();
                        break;
                    case "start": prepareVpn(); break;
                    default:
                        pending = null;
                        request = null;
                        reply.notImplemented();
                }
            });
    }

    private boolean canReadWifi() {
        return checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    private void prepareVpn() {
        try {
            Intent consent = VpnService.prepare(this);
            if (consent == null) authorized();
            else startActivityForResult(consent, VPN);
        } catch (RuntimeException e) {
            finishRequest("androidPermission");
        }
    }

    private void authorized() {
        if (request.method.equals("guard")) {
            finishRequest(MeshService.guard(this, true, request.argument("trusted")));
        } else {
            String invite = request.arguments instanceof String ? (String)request.arguments : null;
            finishRequest(MeshService.connect(this, invite,
                invite == null ? request.argument("selected") : null,
                invite == null && Boolean.TRUE.equals(request.argument("purity")),
                invite == null && Boolean.TRUE.equals(request.argument("create"))));
        }
    }

    private void finishRequest(String error) {
        MethodChannel.Result reply = pending;
        pending = null;
        request = null;
        if (error == null) reply.success(null);
        else reply.error(error, null, null);
    }

    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] grants) {
        if (code == ALERTS) return;
        if (code != WIFI) super.onRequestPermissionsResult(code, permissions, grants);
        else if (pending != null) {
            if (canReadWifi()) prepareVpn();
            else finishRequest("wifiPermission");
        }
    }

    @Override protected void onActivityResult(int code, int result, Intent data) {
        if (code != VPN) super.onActivityResult(code, result, data);
        else if (pending != null) {
            if (result == RESULT_OK) authorized();
            else finishRequest("androidPermission");
        }
    }
}
