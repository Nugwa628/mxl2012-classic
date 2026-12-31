// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URI;
import java.net.URISyntaxException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Map;

/** The channel feed classic/channels/stable.json, schemaVersion 1; unknown fields are ignored. */
final class ClassicFeed {
    static final List<String> SITE_ROOTS = Collections.unmodifiableList(Arrays.asList(
            "https://files.wyrd.games/median-xl-2012/", "https://dl.wyrd.games/median-xl-2012/"));
    static final String CHANNEL_PATH = "classic/channels/stable.json";
    static final String RELEASES_URL = "https://github.com/Nugwa628/mxl2012-classic/releases";

    private static final String PRODUCT = "median-xl-2012-classic";
    private static final String CHANNEL = "stable";
    private static final int MAX_BYTES = 256 * 1024;
    private static final int READ_MS = 8000;

    static final class Patch {
        String id;
        String filename;
        String path;
        long size;
        String sha256;
    }

    static final class Overlay {
        String id;
        String filename;
        String path;
        long size;
        String sha256;
        boolean required = true;
    }

    static final class AndroidBuild {
        int versionCode;
        String versionName;
        String path;
        long size;
        String sha256;
        String downloadPageUrl;  // null when the feed has none
    }

    String version;
    String releaseNotesUrl;  // null when the feed has none
    Patch patch;             // null when the feed has none
    Overlay warlockOverlay;  // null when the feed has none
    AndroidBuild android;    // null when the feed has none
    String siteRoot = SITE_ROOTS.get(0);  // the one that answered

    /** The first root that gives a feed that reads. */
    static ClassicFeed fetch(List<String> roots) throws IOException {
        IOException last = new IOException("no site to ask");
        for (String root : roots) {
            try {
                ClassicFeed feed = parse(get(CdnHttp.join(root, CHANNEL_PATH), roots));
                feed.siteRoot = root;
                return feed;
            } catch (IOException e) {
                last = e;
            }
        }
        throw last;
    }

    private static String get(String url, List<String> roots) throws IOException {
        HttpURLConnection connection = CdnHttp.open(url, READ_MS, roots);
        try (InputStream in = connection.getInputStream()) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] part = new byte[8192];
            for (int got; (got = in.read(part)) >= 0; ) {
                if (out.size() + got > MAX_BYTES) {
                    throw new IOException("feed too large");
                }
                out.write(part, 0, got);
            }
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        } finally {
            connection.disconnect();
        }
    }

    static ClassicFeed parse(String text) throws IOException {
        try {
            Map<?, ?> json = object(Json.parse(text));
            if (number(json, "schemaVersion") != 1) {
                throw new IllegalArgumentException("another schemaVersion");
            }
            if (!string(json, "product").equals(PRODUCT) || !string(json, "channel").equals(CHANNEL)) {
                throw new IllegalArgumentException("another product or channel");
            }
            ClassicFeed feed = new ClassicFeed();
            feed.version = string(json, "version");
            feed.releaseNotesUrl = optional(json, "releaseNotesUrl");
            if (json.get("patch") != null) {
                Map<?, ?> from = object(json.get("patch"));
                Patch patch = new Patch();
                patch.id = string(from, "id");
                patch.filename = string(from, "filename");
                patch.path = path(from);
                patch.size = size(from);
                patch.sha256 = sha(from);
                if (!PatchDownloader.isFileName(patch.filename)) {
                    throw new IllegalArgumentException("bad filename");
                }
                feed.patch = patch;
            }
            if (json.get("warlockOverlay") != null) {
                Map<?, ?> from = object(json.get("warlockOverlay"));
                Overlay overlay = new Overlay();
                overlay.id = string(from, "id");
                overlay.filename = string(from, "filename");
                overlay.path = path(from);
                overlay.size = size(from);
                overlay.sha256 = sha(from);
                if (!PatchDownloader.isFileName(overlay.filename)
                        || !overlay.filename.equalsIgnoreCase(PatchDownloader.DEFAULT_OVERLAY_FILENAME)) {
                    throw new IllegalArgumentException("bad warlockOverlay filename");
                }
                Object req = from.get("required");
                if (req != null) {
                    if (!(req instanceof Boolean)) {
                        throw new IllegalArgumentException("bad warlockOverlay required");
                    }
                    overlay.required = (Boolean) req;
                }
                feed.warlockOverlay = overlay;
            }
            if (json.get("android") != null) {
                Map<?, ?> from = object(json.get("android"));
                AndroidBuild build = new AndroidBuild();
                long code = number(from, "versionCode");
                if (code < 1 || code > Integer.MAX_VALUE) {
                    throw new IllegalArgumentException("bad versionCode");
                }
                build.versionCode = (int) code;
                build.versionName = string(from, "versionName");
                build.path = path(from);
                build.size = size(from);
                build.sha256 = sha(from);
                build.downloadPageUrl = optional(from, "downloadPageUrl");
                feed.android = build;
            }
            return feed;
        } catch (IllegalArgumentException e) {
            throw new IOException("bad feed: " + e.getMessage());
        }
    }

    static boolean isUpdateAvailable(ClassicFeed feed, int installedVersionCode) {
        return feed != null && feed.android != null && feed.android.versionCode > installedVersionCode;
    }

    /** The page to get the update from; always https. */
    String downloadPageUrl() {
        if (android != null && isHttps(android.downloadPageUrl)) {
            return android.downloadPageUrl;
        }
        return isHttps(releaseNotesUrl) ? releaseNotesUrl : RELEASES_URL;
    }

    /** The APK itself; null without an android block. */
    String apkUrl() {
        return android == null ? null : CdnHttp.join(siteRoot, android.path);
    }

    static boolean isHttps(String url) {
        if (url == null) {
            return false;
        }
        try {
            URI uri = new URI(url);
            return "https".equalsIgnoreCase(uri.getScheme()) && uri.getHost() != null;
        } catch (URISyntaxException e) {
            return false;
        }
    }

    private static Map<?, ?> object(Object value) {
        if (!(value instanceof Map)) {
            throw new IllegalArgumentException("not an object");
        }
        return (Map<?, ?>) value;
    }

    private static String string(Map<?, ?> json, String key) {
        Object value = json.get(key);
        if (!(value instanceof String) || ((String) value).isEmpty()) {
            throw new IllegalArgumentException("no " + key);
        }
        return (String) value;
    }

    private static String optional(Map<?, ?> json, String key) {
        return json.get(key) == null ? null : string(json, key);
    }

    private static long number(Map<?, ?> json, String key) {
        Object value = json.get(key);
        if (!(value instanceof Long)) {
            throw new IllegalArgumentException("no " + key);
        }
        return (Long) value;
    }

    private static String path(Map<?, ?> json) {
        String path = string(json, "path");
        if (!CdnHttp.isSafePath(path)) {
            throw new IllegalArgumentException("bad path");
        }
        return path;
    }

    private static long size(Map<?, ?> json) {
        long size = number(json, "size");
        if (size <= 0) {
            throw new IllegalArgumentException("bad size");
        }
        return size;
    }

    private static String sha(Map<?, ?> json) {
        String sha = string(json, "sha256");
        if (!PatchDownloader.isSha256(sha)) {
            throw new IllegalArgumentException("bad sha256");
        }
        return sha;
    }
}
