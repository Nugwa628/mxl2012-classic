// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import java.io.IOException;
import java.net.HttpURLConnection;
import java.net.URL;

/** The one way the app asks the CDN for a file. */
final class CdnHttp {
    private static final int CONNECT_MS = 5000;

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

    /** An answer of 200; the caller disconnects. */
    static HttpURLConnection open(String address, int readMs) throws IOException {
        URL url = new URL(address);
        if (!url.getProtocol().equals("https") && !url.getProtocol().equals("http")) {
            throw new IOException("not a web address");
        }
        HttpURLConnection connection = (HttpURLConnection) url.openConnection();
        connection.setConnectTimeout(CONNECT_MS);
        connection.setReadTimeout(readMs);
        connection.setRequestProperty("Accept-Encoding", "identity");
        try {
            int code = connection.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IOException("HTTP " + code);
            }
            return connection;
        } catch (IOException e) {
            connection.disconnect();
            throw e;
        }
    }
}
