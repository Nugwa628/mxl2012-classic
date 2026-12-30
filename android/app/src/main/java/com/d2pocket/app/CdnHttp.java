// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import java.io.IOException;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.List;

/** The one way the app asks the CDN for a file. */
final class CdnHttp {
    private static final int CONNECT_MS = 5000;
    private static final int MAX_REDIRECTS = 3;

    private CdnHttp() {
    }

    /** root may end with "/" or not; path never starts with one. */
    static String join(String root, String path) {
        return root.endsWith("/") ? root + path : root + "/" + path;
    }

    /** A relative path on the CDN that can't leave the site root. */
    static boolean isSafePath(String path) {
        if (path == null || !path.matches("[A-Za-z0-9._+/-]+")) {
            return false;
        }
        for (String part : path.split("/", -1)) {
            if (part.isEmpty() || part.equals(".") || part.equals("..")) {
                return false;
            }
        }
        return true;
    }

    /** An answer of 200 from the origin of one of the roots, also after redirects; the caller disconnects. */
    static HttpURLConnection open(String address, int readMs, List<String> roots) throws IOException {
        URL url = new URL(address);
        for (int redirects = 0; ; redirects++) {
            checkAllowed(url, roots);
            HttpURLConnection connection = (HttpURLConnection) url.openConnection();
            connection.setInstanceFollowRedirects(false);
            connection.setConnectTimeout(CONNECT_MS);
            connection.setReadTimeout(readMs);
            connection.setRequestProperty("Accept-Encoding", "identity");
            boolean answered = false;
            try {
                int code = connection.getResponseCode();
                if (code == HttpURLConnection.HTTP_OK) {
                    answered = true;
                    return connection;
                }
                boolean redirect = code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
                String location = connection.getHeaderField("Location");
                if (!redirect || location == null || redirects == MAX_REDIRECTS) {
                    throw new IOException("HTTP " + code);
                }
                URL next = new URL(url, location);
                if (url.getProtocol().equalsIgnoreCase("https") && !next.getProtocol().equalsIgnoreCase("https")) {
                    throw new IOException("redirect leaves https");
                }
                url = next;
            } finally {
                if (!answered) {
                    connection.disconnect();
                }
            }
        }
    }

    private static void checkAllowed(URL url, List<String> roots) throws IOException {
        if (isWeb(url)) {
            for (String root : roots) {
                URL allowed = new URL(root);
                if (isWeb(allowed) && allowed.getProtocol().equalsIgnoreCase(url.getProtocol())
                        && allowed.getHost().equalsIgnoreCase(url.getHost()) && port(allowed) == port(url)) {
                    return;
                }
            }
        }
        throw new IOException("not an allowed address");
    }

    /** https, or plain http to this device itself (tests); never with a user name. */
    private static boolean isWeb(URL url) {
        if (url.getUserInfo() != null || url.getHost().isEmpty()) {
            return false;
        }
        if (url.getProtocol().equalsIgnoreCase("https")) {
            return true;
        }
        String host = url.getHost();
        return url.getProtocol().equalsIgnoreCase("http")
                && (host.equals("127.0.0.1") || host.equalsIgnoreCase("localhost") || host.equals("[::1]"));
    }

    private static int port(URL url) {
        return url.getPort() >= 0 ? url.getPort() : url.getDefaultPort();
    }
}
