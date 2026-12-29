// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

package org.axisnetwork.xtrim;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.*;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import org.json.JSONArray;
import java.util.ArrayList;
import java.util.List;

// Only a positively identified default Wi-Fi can release the tunnel.
// An unknown SSID, a lost network or missing permission is never trusted.
final class Guard {
    static final String MANUAL = "manual", AUTO = "auto", PURITY = "purity";

    static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("mesh", Context.MODE_PRIVATE);
    }

    static String mode(Context context) {
        return prefs(context).getString("mode", MANUAL);
    }

    static List<String> names(Context context) {
        List<String> names = new ArrayList<>();
        try {
            JSONArray saved = new JSONArray(prefs(context).getString("wifi", "[]"));
            for (int i = 0; i < saved.length(); i++) names.add(saved.getString(i));
        } catch (org.json.JSONException e) { names.clear(); }
        return names;
    }

    private final MeshService service;
    private final ConnectivityManager manager;
    private ConnectivityManager.NetworkCallback observer;
    private Network current;
    private List<String> trusted;

    Guard(MeshService service) {
        this.service = service;
        manager = service.getSystemService(ConnectivityManager.class);
    }

    void close() {
        if (observer != null) manager.unregisterNetworkCallback(observer);
        observer = null;
        current = null;
    }

    @SuppressWarnings("deprecation") // WifiInfo via TransportInfo requires Android 12.
    private boolean trusted(NetworkCapabilities caps) {
        if (trusted.isEmpty() || caps == null ||
            !caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ||
            !caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN)) return false;
        try {
            WifiInfo info;
            if (Build.VERSION.SDK_INT >= 31) {
                if (!(caps.getTransportInfo() instanceof WifiInfo)) return false;
                info = (WifiInfo)caps.getTransportInfo();
            } else {
                WifiManager wifi = service.getApplicationContext().getSystemService(WifiManager.class);
                if (wifi == null) return false;
                info = wifi.getConnectionInfo();
            }
            String ssid = info == null ? null : info.getSSID();
            // Only the quoted form is a UTF-8 name. Do not trust a hex encoding.
            return ssid != null && ssid.length() > 2 && ssid.startsWith("\"") && ssid.endsWith("\"")
                && trusted.contains(ssid.substring(1, ssid.length() - 1));
        } catch (SecurityException e) {
            return false;
        }
    }

    private void update(Network network, NetworkCapabilities caps) {
        current = network;
        service.setWanted(!trusted(caps));
    }

    void watch(List<String> names, Handler handler) {
        close();
        trusted = names;
        // Purity and an empty allowlist always need the tunnel, even before
        // the first network comes up. AXIS handles changes of path in place.
        if (names.isEmpty()) { service.setWanted(true); return; }
        class Changes extends ConnectivityManager.NetworkCallback {
            Changes() { super(); }
            Changes(int flags) { super(flags); }
            @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) {
                if (observer == this) update(network, caps);
            }
            @Override public void onLost(Network network) {
                if (observer == this && network.equals(current)) update(null, null);
            }
        }
        Changes changes = Build.VERSION.SDK_INT >= 31
            ? new Changes(ConnectivityManager.NetworkCallback.FLAG_INCLUDE_LOCATION_INFO)
            : new Changes();
        // A VPN owner can receive its own tunnel as the default network, even
        // when excluded from the routes. Observe the best physical network.
        if (Build.VERSION.SDK_INT >= 31) {
            NetworkRequest physical = new NetworkRequest.Builder()
                .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                .addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN).build();
            manager.registerBestMatchingNetworkCallback(physical, changes, handler);
        } else manager.registerDefaultNetworkCallback(changes, handler);
        observer = changes;
        // A synchronous capabilities query redacts the SSID. Wait for the
        // location-aware callback on Wi-Fi to avoid a spurious connection.
        Network active = manager.getActiveNetwork();
        NetworkCapabilities caps = active == null ? null : manager.getNetworkCapabilities(active);
        if (caps == null || !caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ||
            !caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)) service.setWanted(true);
    }
}
