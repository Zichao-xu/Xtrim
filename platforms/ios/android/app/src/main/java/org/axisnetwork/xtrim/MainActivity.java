package org.axisnetwork.xtrim;

import android.content.Intent;
import android.net.VpnService;
import io.flutter.embedding.android.FlutterActivity;
import io.flutter.embedding.engine.FlutterEngine;
import io.flutter.plugin.common.MethodCall;
import io.flutter.plugin.common.MethodChannel;

public final class MainActivity extends FlutterActivity {
    private static final int VPN = 1;
    private MethodChannel.Result pending;
    private MethodCall request;

    @Override public void configureFlutterEngine(FlutterEngine engine) {
        super.configureFlutterEngine(engine);
        new MethodChannel(engine.getDartExecutor().getBinaryMessenger(), "xtrim/mesh")
            .setMethodCallHandler((call, reply) -> {
                switch (call.method) {
                    case "status": reply.success(MeshService.status(this)); break;
                    case "stop":
                        MeshService.disconnect();
                        reply.success(null);
                        break;
                    case "start":
                        if (pending != null) {
                            reply.error("busy", null, null);
                            return;
                        }
                        pending = reply;
                        request = call;
                        try {
                            Intent consent = VpnService.prepare(this);
                            if (consent == null) finishConsent(true);
                            else startActivityForResult(consent, VPN);
                        } catch (RuntimeException e) {
                            finishConsent(false);
                        }
                        break;
                    default: reply.notImplemented();
                }
            });
    }

    private void finishConsent(boolean allowed) {
        if (pending == null) return;
        MethodChannel.Result reply = pending;
        MethodCall call = request;
        pending = null;
        request = null;
        String error = "androidPermission";
        if (allowed) {
            String invite = call.arguments instanceof String ? (String)call.arguments : null;
            error = MeshService.connect(this, invite, invite == null ? call.argument("selected") : null);
        }
        if (error == null) reply.success(null);
        else reply.error(error, null, null);
    }

    @Override protected void onActivityResult(int code, int result, Intent data) {
        if (code == VPN) finishConsent(result == RESULT_OK);
        else super.onActivityResult(code, result, data);
    }
}
