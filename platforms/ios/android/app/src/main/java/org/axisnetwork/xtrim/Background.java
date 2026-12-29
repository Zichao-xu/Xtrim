// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

package org.axisnetwork.xtrim;

import android.annotation.SuppressLint;
import android.content.Context;
import android.graphics.Color;
import android.net.Uri;
import android.util.Base64;
import android.webkit.WebMessage;
import android.webkit.WebMessagePort;
import android.view.View;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;
import io.flutter.FlutterInjector;
import io.flutter.embedding.engine.FlutterEngine;
import io.flutter.plugin.common.MethodChannel;
import io.flutter.plugin.common.StandardMessageCodec;
import io.flutter.plugin.platform.PlatformView;
import io.flutter.plugin.platform.PlatformViewFactory;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Local drawing surface only. The dashboard and all input stay in Flutter. */
final class Background extends WebViewClient implements PlatformView {
    private static final String TYPE = "xtrim/background";
    private final FrameLayout host;
    private final MethodChannel channel;
    private WebView web;
    private String state;
    private WebMessagePort light;
    private boolean ready, reported, disposed, updating, received;

    static boolean supports(Object name) {
        return "accord".equals(name) || "register".equals(name);
    }

    static void register(FlutterEngine engine) {
        engine.getPlatformViewsController().getRegistry().registerViewFactory(TYPE,
            new PlatformViewFactory(StandardMessageCodec.INSTANCE) {
                @Override public PlatformView create(Context context, int id, Object args) {
                    return new Background(context, args, new MethodChannel(
                        engine.getDartExecutor().getBinaryMessenger(), TYPE + "/" + id));
                }
            });
    }

    @SuppressLint("SetJavaScriptEnabled")
    private Background(Context context, Object name, MethodChannel channel) {
        this.channel = channel;
        host = new FrameLayout(context);
        host.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS);
        host.setDescendantFocusability(FrameLayout.FOCUS_BLOCK_DESCENDANTS);
        channel.setMethodCallHandler((call, reply) -> {
            if (call.method.equals("update") && call.arguments instanceof Map) {
                state = new JSONObject((Map<?, ?>) call.arguments).toString();
                received = true;
                reply.success(null);
                update();
            } else reply.notImplemented();
        });

        if (!supports(name)) return;
        String key = FlutterInjector.instance().flutterLoader()
            .getLookupKeyForAsset("assets/motion/" + name + ".html");
        // An opaque data origin avoids giving the renderer access to app files.
        try (InputStream input = context.getAssets().open(key)) {
            ByteArrayOutputStream html = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = input.read(buf)) != -1;) html.write(buf, 0, n);
            web = new WebView(context);
            web.setBackgroundColor(Color.TRANSPARENT);
            web.setFocusable(false);
            web.setEnabled(false);
            web.setWebViewClient(this);
            WebSettings settings = web.getSettings();
            settings.setBlockNetworkLoads(true);
            settings.setAllowContentAccess(false);
            settings.setAllowFileAccess(false);
            settings.setDomStorageEnabled(false);
            settings.setJavaScriptEnabled(true);
            host.addView(web);
            web.loadData(Base64.encodeToString(html.toByteArray(), Base64.NO_WRAP),
                "text/html", "base64");
        } catch (IOException | RuntimeException unavailable) {
            // Some TV builds ship without a WebView provider.
            fail();
        }
    }

    @Override public View getView() { return host; }

    @Override public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
        return true;
    }

    @Override public void onPageFinished(WebView view, String url) {
        if (disposed || web == null || ready) return;
        // A private one-way message port for the local data document. It has
        // an opaque origin and navigation and network access are disabled.
        WebMessagePort[] ports = view.createWebMessageChannel();
        light = ports[0];
        light.setWebMessageCallback(new WebMessagePort.WebMessageCallback() {
            @Override public void onMessage(WebMessagePort port, WebMessage msg) {
                String data = msg.getData();
                if (disposed || data == null || data.length() > 1024) return;
                try {
                    JSONArray values = new JSONArray(data);
                    if (values.length() != 4 && values.length() != 23) return;
                    ArrayList<Double> sample = new ArrayList<>(values.length());
                    for (int i = 0; i < values.length(); i++) sample.add(values.getDouble(i));
                    channel.invokeMethod("light", sample);
                } catch (JSONException ignored) {
                    // Reflection is optional.
                }
            }
        });
        view.evaluateJavascript("window.onmessage = e => {const port = e.ports[0];"
                + "window.reflect = v => port.postMessage(JSON.stringify(v));}", ignored -> {
            if (disposed || web == null) return;
            view.postWebMessage(new WebMessage("light", new WebMessagePort[]{ports[1]}), Uri.EMPTY);
            ready = true;
            update();
        });
    }

    private void update() {
        if (state == null || disposed || updating) return;
        if (web == null) {
            fail();
        } else if (ready) {
            String latest = state;
            state = null;
            updating = true;
            web.evaluateJavascript("window.xtrim(" + latest + ")", result -> {
                updating = false;
                if (!"true".equals(result)) fail();
                else update();
            });
        }
    }

    @Override public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError error) {
        if (request.isForMainFrame()) fail();
    }

    @Override public boolean onRenderProcessGone(WebView view, RenderProcessGoneDetail detail) {
        fail();
        return true;
    }

    private void fail() {
        release();
        // Wait for the first update so Flutter's handler is already installed.
        if (!received || reported || disposed) return;
        reported = true;
        channel.invokeMethod("failed", null);
    }

    private void release() {
        if (web == null) return;
        if (light != null) light.close();
        host.removeView(web);
        web.destroy();
        web = null;
    }

    @Override public void dispose() {
        disposed = true;
        channel.setMethodCallHandler(null);
        release();
    }
}
