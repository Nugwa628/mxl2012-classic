// SPDX-License-Identifier: AGPL-3.0-or-later
// Offline, JDK only: javac -d OUT main/{Json,CdnHttp,ClassicFeed,PatchDownloader,PatchSetup}.java this.java && java -cp OUT com.d2pocket.app.ClassicFeedAndPatchTest
package com.d2pocket.app;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

public final class ClassicFeedAndPatchTest {
    private static final String SHA = repeat("a", 64);
    private static final String FEED = "{\"schemaVersion\":1,\"product\":\"median-xl-2012-classic\",\"channel\":\"stable\","
            + "\"version\":\"classic-beta-1.0.0\",\"releaseNotesUrl\":\"https://example.org/notes\",\"future\":{\"a\":[1,2.5,null,true]},"
            + "\"patch\":{\"id\":\"median-v005\",\"filename\":\"Patch_D2.mpq\",\"path\":\"classic/patches/median-v005/Patch_D2.mpq\","
            + "\"size\":168375551,\"sha256\":\"" + PatchDownloader.DEFAULT_PATCH_SHA256 + "\"},"
            + "\"android\":{\"versionCode\":2,\"versionName\":\"1.0.0-beta.1\",\"path\":\"classic/releases/x/app.apk\","
            + "\"size\":5,\"sha256\":\"" + SHA + "\",\"downloadPageUrl\":\"https://example.org/page\",\"extra\":\"\\u0041\"}}";

    private static final String BARE =
            "{\"schemaVersion\":1,\"product\":\"median-xl-2012-classic\",\"channel\":\"stable\",\"version\":\"v\"}";

    private static int sChecks;

    public static void main(String[] args) throws Exception {
        parsing();
        versions();
        paths();
        setup();
        try (Site primary = new Site(); Site mirror = new Site()) {
            feedFetch(primary, mirror);
            downloads(primary, mirror);
            redirects(primary, mirror);
            overlapping(primary);
        }
        System.out.println("OK: " + sChecks + " checks");
    }

    private static void parsing() throws Exception {
        ClassicFeed feed = ClassicFeed.parse(FEED);
        check(feed.version.equals("classic-beta-1.0.0"), "version");
        check(feed.patch.size == 168375551L && feed.patch.id.equals("median-v005"), "patch");
        check(feed.android.versionCode == 2 && feed.android.versionName.equals("1.0.0-beta.1"), "android");
        check(feed.downloadPageUrl().equals("https://example.org/page"), "download page");
        check(feed.apkUrl().equals("https://files.wyrd.games/median-xl-2012/classic/releases/x/app.apk"), "apk url");
        check(PatchDownloader.pathFor(feed).equals(PatchDownloader.DEFAULT_PATCH_PATH), "feed path");
        check(PatchDownloader.pathFor(ClassicFeed.parse(FEED.replace("classic/patches/median-v005/", "classic/patches/other/")))
                .equals("classic/patches/other/Patch_D2.mpq"), "moved patch");
        check(PatchDownloader.pathFor(ClassicFeed.parse(FEED.replace("168375551", "7").replace("median-v005/", "other/")))
                .equals(PatchDownloader.DEFAULT_PATCH_PATH), "another patch is not taken");
        check(PatchDownloader.pathFor(null).equals(PatchDownloader.DEFAULT_PATCH_PATH), "no feed");
        check(ClassicFeed.parse(FEED.replace("https://example.org/page", "http://example.org/page")).downloadPageUrl()
                .equals("https://example.org/notes"), "http page falls back to notes");
        check(ClassicFeed.parse(BARE).downloadPageUrl().equals(ClassicFeed.RELEASES_URL),
                "default page");
        for (String bad : new String[] {"", "{", "[]", "null", "{}", FEED + "x",
                FEED.replace("\"schemaVersion\":1", "\"schemaVersion\":2"),
                FEED.replace("\"versionCode\":2", "\"versionCode\":\"2\""), FEED.replace(SHA, "abc"),
                FEED.replace("\"size\":5", "\"size\":0"), repeat("[", 100000),
                FEED.replace("median-xl-2012-classic", "median-xl-2012"), FEED.replace("\"channel\":\"stable\"", "\"channel\":\"test\""),
                FEED.replace("\"product\":\"median-xl-2012-classic\",", ""), FEED.replace("\"channel\":\"stable\",", "")}) {
            rejects(bad);
        }
    }

    private static void versions() throws Exception {
        ClassicFeed feed = ClassicFeed.parse(FEED);
        check(ClassicFeed.isUpdateAvailable(feed, 1), "newer");
        check(!ClassicFeed.isUpdateAvailable(feed, 2), "same");
        check(!ClassicFeed.isUpdateAvailable(feed, 3), "older");
        check(!ClassicFeed.isUpdateAvailable(null, 1), "no feed");
        check(!ClassicFeed.isUpdateAvailable(ClassicFeed.parse(BARE), 1), "no android");
    }

    private static void paths() throws Exception {
        for (String bad : new String[] {"../Patch_D2.mpq", "/etc/passwd", "a\\\\b", "a//b", "a b", "a/..", "http://x/y"}) {
            rejects(FEED.replace("classic/patches/median-v005/Patch_D2.mpq", bad));
        }
        for (String bad : new String[] {"../Patch_D2.mpq", "/etc/passwd", "a\\\\b", "a/b"}) {
            rejects(FEED.replace("\"filename\":\"Patch_D2.mpq\"", "\"filename\":\"" + bad + "\""));
        }
        check(CdnHttp.join("https://h/r/", "a").equals("https://h/r/a"), "join with slash");
        check(CdnHttp.join("https://h/r", "a").equals("https://h/r/a"), "join without slash");
        File dir = folder();
        for (String[] bad : new String[][] {{"../x", "Patch_D2.mpq"}, {"/x", "Patch_D2.mpq"}, {"a\\b", "Patch_D2.mpq"},
                {"x", "../Patch_D2.mpq"}, {"x", "/etc/passwd"}, {"x", "a\\b"}}) {
            fails(PatchDownloader.Failure.Kind.INVALID, Arrays.asList("http://127.0.0.1:1/"), bad[0], dir, bad[1], 1, SHA);
        }
    }

    private static void setup() {
        // Without the originals nothing starts and nothing is settled; with them and no patch it does, once.
        FakePhone phone = new FakePhone();
        PatchSetup setup = new PatchSetup(phone);
        check(!setup.startByItself(false, false) && setup.state() == PatchSetup.State.IDLE && !phone.held, "no originals");
        check(setup.startByItself(true, false) && setup.state() == PatchSetup.State.RUNNING, "starts by itself");
        check(phone.starts == 1 && !setup.startByItself(true, false) && phone.starts == 1, "one at a time");
        setup.succeeded();
        check(setup.state() == PatchSetup.State.DONE && phone.held && phone.ends == 1, "success");
        check(!setup.startByItself(true, false) && !new PatchSetup(phone).startByItself(true, false),
                "a removed mod does not come back by itself");

        // A verified patch that is there settles it without a download.
        phone = new FakePhone();
        setup = new PatchSetup(phone);
        check(!setup.startByItself(true, true) && setup.state() == PatchSetup.State.IDLE, "patch there");
        check(phone.starts == 0 && phone.held && !setup.startByItself(true, false), "patch there is for good");

        // No failure starts again, here or in the next process; the player's tap does.
        for (PatchDownloader.Failure.Kind kind : PatchDownloader.Failure.Kind.values()) {
            phone = new FakePhone();
            setup = new PatchSetup(phone);
            setup.startByItself(true, false);
            setup.failed(kind);
            check(setup.state() == PatchSetup.State.FAILED && setup.failure() == kind, kind + " failed");
            for (int look = 0; look < 3; look++) {
                check(!setup.startByItself(true, false), kind + " no loop");
            }
            check(!new PatchSetup(phone).startByItself(true, false) && phone.starts == 1, kind + " not after a restart");
            setup.start();
            check(setup.state() == PatchSetup.State.RUNNING && setup.failure() == null && phone.starts == 2, "retry");
            setup.succeeded();
            check(setup.state() == PatchSetup.State.DONE, "retry succeeds");
        }

        phone = new FakePhone();
        setup = new PatchSetup(phone);
        setup.startByItself(true, false);
        setup.cancel();
        check(setup.state() == PatchSetup.State.STOPPED && phone.ends == 1 && phone.held, "cancel");
        check(!setup.startByItself(true, false) && !new PatchSetup(phone).startByItself(true, false), "cancel stays");
        setup.failed(PatchDownloader.Failure.Kind.CANCELLED);
        setup.succeeded();
        check(setup.state() == PatchSetup.State.STOPPED && phone.ends == 1, "a late end changes nothing");
        setup.start();
        check(setup.state() == PatchSetup.State.RUNNING && phone.starts == 2, "retry after cancel");

        // The player's own download needs no first look, and the screen that closes on it is no no.
        phone = new FakePhone();
        setup = new PatchSetup(phone);
        setup.start();
        setup.dropped();
        check(setup.state() == PatchSetup.State.IDLE && phone.ends == 1 && !phone.held, "dropped");
        check(setup.startByItself(true, false), "starts again after being dropped");
        setup.failed(PatchDownloader.Failure.Kind.NETWORK);
        setup.dropped();
        check(setup.state() == PatchSetup.State.FAILED && phone.ends == 2, "dropped keeps a failure");
    }

    private static final class FakePhone implements PatchSetup.Phone {
        boolean held;
        int starts;
        int ends;

        @Override
        public boolean held() {
            return held;
        }

        @Override
        public void hold() {
            held = true;
        }

        @Override
        public void startDownload() {
            starts++;
        }

        @Override
        public void endDownload() {
            ends++;
        }
    }

    private static void feedFetch(Site primary, Site mirror) throws Exception {
        List<String> roots = Arrays.asList(primary.root, mirror.root);
        String path = "/site/" + ClassicFeed.CHANNEL_PATH;
        primary.files.put(path, bytes(FEED));
        mirror.files.put(path, bytes(FEED.replace("classic-beta-1.0.0", "from-mirror")));
        ClassicFeed feed = ClassicFeed.fetch(roots);
        check(feed.version.equals("classic-beta-1.0.0") && feed.siteRoot.equals(primary.root), "primary");
        primary.files.remove(path);
        check(ClassicFeed.fetch(roots).version.equals("from-mirror"), "500 falls back");
        check(ClassicFeed.fetch(Arrays.asList(dead(), mirror.root)).siteRoot.equals(mirror.root), "unreachable falls back");
        primary.files.put(path, new byte[300 * 1024]);
        check(ClassicFeed.fetch(roots).version.equals("from-mirror"), "too large falls back");
        try {
            ClassicFeed.fetch(Arrays.asList(dead(), "file:///tmp/"));
            check(false, "nothing answers");
        } catch (IOException expected) {
            sChecks++;
        }
    }

    private static void downloads(Site primary, Site mirror) throws Exception {
        List<String> roots = Arrays.asList(primary.root, mirror.root);
        byte[] good = new byte[300000];
        new java.util.Random(1).nextBytes(good);
        String sha = sha(good);
        File dir = folder();
        File target = new File(dir, "Patch_D2.mpq");

        primary.files.put("/site/p", good);
        List<Long> seen = new ArrayList<>();
        File got = PatchDownloader.download(roots, "p", dir, "Patch_D2.mpq", good.length, sha,
                (done, total) -> seen.add(done), new AtomicBoolean());
        check(got.equals(target) && Arrays.equals(Files.readAllBytes(target.toPath()), good), "placed");
        check(seen.size() > 1 && seen.get(seen.size() - 1) == good.length, "progress");
        check(PatchDownloader.verifyInstalledPatch(target, good.length, sha.toUpperCase()), "verify");
        check(!PatchDownloader.verifyInstalledPatch(target, good.length, SHA), "verify wrong hash");
        clean(dir);

        primary.files.remove("/site/p");
        mirror.files.put("/site/p", good);
        Files.delete(target.toPath());
        PatchDownloader.download(roots, "p", dir, "Patch_D2.mpq", good.length, sha, (d, t) -> { }, new AtomicBoolean());
        check(target.length() == good.length, "mirror");
        mirror.files.clear();

        byte[] old = bytes("old patch");
        Files.write(target.toPath(), old);
        byte[] corrupt = good.clone();
        corrupt[7] ^= 1;
        primary.files.put("/site/p", corrupt);
        fails(PatchDownloader.Failure.Kind.MISMATCH, roots, "p", dir, "Patch_D2.mpq", good.length, sha);
        kept(dir, target, old);
        primary.files.put("/site/p", Arrays.copyOf(good, good.length + 1));
        fails(PatchDownloader.Failure.Kind.MISMATCH, roots, "p", dir, "Patch_D2.mpq", good.length, sha);
        kept(dir, target, old);
        primary.files.put("/site/p", Arrays.copyOf(good, good.length - 1));
        fails(PatchDownloader.Failure.Kind.NETWORK, Arrays.asList(primary.root), "p", dir, "Patch_D2.mpq", good.length, sha);
        kept(dir, target, old);

        primary.files.put("/site/p", good);
        AtomicBoolean cancelled = new AtomicBoolean();
        try {
            PatchDownloader.download(roots, "p", dir, "Patch_D2.mpq", good.length, sha, (done, total) -> {
                if (done > 0) {
                    cancelled.set(true);
                }
            }, cancelled);
            check(false, "cancel");
        } catch (PatchDownloader.Failure e) {
            check(e.kind == PatchDownloader.Failure.Kind.CANCELLED, "cancel " + e.kind);
        }
        kept(dir, target, old);
    }

    private static void redirects(Site primary, Site other) throws Exception {
        List<String> roots = Arrays.asList(primary.root);
        byte[] good = bytes("patch bytes");
        String sha = sha(good);
        File dir = folder();

        primary.redirects.put("/site/p", "/site/q");
        primary.files.put("/site/q", good);
        File got = PatchDownloader.download(roots, "p", dir, "Patch_D2.mpq", good.length, sha, (d, t) -> { },
                new AtomicBoolean());
        check(Arrays.equals(Files.readAllBytes(got.toPath()), good), "same origin redirect");

        other.files.put("/site/q", good);
        primary.redirects.put("/site/p", other.root + "q");
        int asked = other.requests.get();
        fails(PatchDownloader.Failure.Kind.NETWORK, roots, "p", dir, "Patch_D2.mpq", good.length, sha);
        check(other.requests.get() == asked, "another origin is not asked");
        PatchDownloader.download(Arrays.asList(primary.root, other.root), "p", dir, "Patch_D2.mpq", good.length, sha,
                (d, t) -> { }, new AtomicBoolean());
        check(other.requests.get() == asked + 1, "another root's origin is followed");

        primary.redirects.put("/site/p", "/site/p");
        asked = primary.requests.get();
        refused(primary.root + "p", roots, "HTTP 302");
        check(primary.requests.get() == asked + 4, "three redirects at most");
        primary.redirects.put("/site/p", primary.root.replace("://", "://user:pass@") + "q");
        refused(primary.root + "p", roots, "not an allowed address");
        for (String url : new String[] {"http://example.org/x", "http://127.0.0.1.example.org/x"}) {
            refused(url, Arrays.asList(url), "not an allowed address");
        }
        primary.redirects.put("/site/p", "http://example.org/x");
        refused(primary.root + "p", Arrays.asList(primary.root, "http://example.org/"), "not an allowed address");
        primary.redirects.clear();
    }

    private static void refused(String url, List<String> roots, String why) {
        try {
            CdnHttp.open(url, 2000, roots).disconnect();
            check(false, "opened " + url);
        } catch (IOException e) {
            check(why.equals(e.getMessage()), url + ": " + e.getMessage());
        }
    }

    /** A cancelled download that is still running beside its retry. */
    private static void overlapping(Site site) throws Exception {
        List<String> roots = Arrays.asList(site.root);
        byte[] good = new byte[300000];
        new java.util.Random(2).nextBytes(good);
        String sha = sha(good);
        File dir = folder();
        Slow first = new Slow(site, "first", good, sha, roots, dir);
        first.cancelled.set(true);
        Slow second = new Slow(site, "second", good, sha, roots, dir);
        check(temps(dir) == 2, "each has its own file");
        first.finish();
        check(first.failure.get().kind == PatchDownloader.Failure.Kind.CANCELLED, "first is cancelled");
        check(temps(dir) == 1, "the second's file stays");
        second.finish();
        check(second.failure.get() == null, "second is done");
        check(Arrays.equals(Files.readAllBytes(new File(dir, "Patch_D2.mpq").toPath()), good), "second's output");
        clean(dir);

        AtomicBoolean cancelled = new AtomicBoolean();
        byte[] old = bytes("old patch");
        File target = new File(dir, "Patch_D2.mpq");
        Files.write(target.toPath(), old);
        site.files.put("/site/p", good);
        try {
            PatchDownloader.download(roots, "p", dir, "Patch_D2.mpq", good.length, sha, (done, total) -> {
                if (done == total) {
                    cancelled.set(true);
                }
            }, cancelled);
            check(false, "cancel after the last byte");
        } catch (PatchDownloader.Failure e) {
            check(e.kind == PatchDownloader.Failure.Kind.CANCELLED, "cancel at the end " + e.kind);
        }
        kept(dir, target, old);
    }

    private static int temps(File dir) {
        return (int) Arrays.stream(dir.list()).filter(name -> name.endsWith(PatchDownloader.TEMP_SUFFIX)).count();
    }

    /** A download on its own thread, held by the site halfway until finish(). */
    private static final class Slow {
        final AtomicBoolean cancelled = new AtomicBoolean();
        final AtomicReference<PatchDownloader.Failure> failure = new AtomicReference<>();
        private final CountDownLatch mRest = new CountDownLatch(1);
        private final Thread mThread;

        Slow(Site site, String path, byte[] body, String sha, List<String> roots, File dir) throws Exception {
            site.files.put("/site/" + path, body);
            site.stalls.put("/site/" + path, mRest);
            CountDownLatch halfway = new CountDownLatch(1);
            mThread = new Thread(() -> {
                try {
                    PatchDownloader.download(roots, path, dir, "Patch_D2.mpq", body.length, sha, (done, total) -> {
                        if (done == body.length / 2) {
                            halfway.countDown();
                        }
                    }, cancelled);
                } catch (PatchDownloader.Failure e) {
                    failure.set(e);
                }
            });
            mThread.start();
            check(halfway.await(10, TimeUnit.SECONDS), path + " started");
        }

        void finish() throws InterruptedException {
            mRest.countDown();
            mThread.join(10000);
            check(!mThread.isAlive(), "ended");
        }
    }

    private static void kept(File dir, File target, byte[] old) throws IOException {
        check(Arrays.equals(Files.readAllBytes(target.toPath()), old), "old file untouched");
        clean(dir);
    }

    private static void clean(File dir) {
        check(Arrays.equals(dir.list(), new String[] {"Patch_D2.mpq"}), "no leftovers: " + Arrays.toString(dir.list()));
    }

    private static void fails(PatchDownloader.Failure.Kind kind, List<String> roots, String path, File dir, String name,
            long size, String sha) {
        try {
            PatchDownloader.download(roots, path, dir, name, size, sha, (d, t) -> { }, new AtomicBoolean());
            check(false, "should fail with " + kind);
        } catch (PatchDownloader.Failure e) {
            check(e.kind == kind, kind + " but " + e.kind + " " + e.getMessage());
        }
    }

    private static void rejects(String feed) {
        try {
            ClassicFeed.parse(feed);
            check(false, "accepted " + feed.substring(0, Math.min(200, feed.length())));
        } catch (IOException expected) {
            sChecks++;
        }
    }

    private static void check(boolean ok, String what) {
        if (!ok) {
            throw new AssertionError(what);
        }
        sChecks++;
    }

    private static File folder() throws IOException {
        File dir = Files.createTempDirectory("patch-test").toFile();
        dir.deleteOnExit();
        return dir;
    }

    private static String dead() throws IOException {
        try (ServerSocket socket = new ServerSocket(0)) {
            return "http://127.0.0.1:" + socket.getLocalPort() + "/";
        }
    }

    private static byte[] bytes(String text) {
        return text.getBytes(StandardCharsets.UTF_8);
    }

    private static String sha(byte[] data) throws Exception {
        StringBuilder out = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(data)) {
            out.append(String.format("%02x", b & 255));
        }
        return out.toString();
    }

    private static String repeat(String text, int times) {
        return new String(new char[times]).replace("\0", text);
    }

    /** A loopback CDN: what is not in files answers 500. */
    private static final class Site implements AutoCloseable {
        final Map<String, byte[]> files = new ConcurrentHashMap<>();
        final Map<String, String> redirects = new ConcurrentHashMap<>();
        final Map<String, CountDownLatch> stalls = new ConcurrentHashMap<>();
        final AtomicInteger requests = new AtomicInteger();
        private final ServerSocket mServer;
        final String root;

        Site() throws IOException {
            mServer = new ServerSocket(0, 16, InetAddress.getByName("127.0.0.1"));
            root = "http://127.0.0.1:" + mServer.getLocalPort() + "/site/";
            Thread thread = new Thread(this::serve);
            thread.setDaemon(true);
            thread.start();
        }

        private void serve() {
            while (!mServer.isClosed()) {
                try {
                    Socket client = mServer.accept();
                    Thread thread = new Thread(() -> {
                        try (Socket open = client) {
                            answer(open);
                        } catch (IOException | InterruptedException gone) {
                            // The client stopped reading.
                        }
                    });
                    thread.setDaemon(true);
                    thread.start();
                } catch (IOException closed) {
                    return;
                }
            }
        }

        private void answer(Socket client) throws IOException, InterruptedException {
            BufferedReader in = new BufferedReader(new InputStreamReader(client.getInputStream(), StandardCharsets.US_ASCII));
            String request = in.readLine();
            for (String line = request; line != null && !line.isEmpty(); ) {
                line = in.readLine();
            }
            if (request == null) {
                return;
            }
            requests.incrementAndGet();
            String path = request.split(" ")[1];
            byte[] body = files.get(path);
            OutputStream out = client.getOutputStream();
            String location = redirects.get(path);
            if (location != null) {
                out.write(bytes("HTTP/1.1 302 Found\r\nLocation: " + location + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"));
                out.flush();
                return;
            }
            String head = body == null ? "500 Error\r\nContent-Length: 0" : "200 OK";
            out.write(bytes("HTTP/1.1 " + head + "\r\nConnection: close\r\n\r\n"));
            CountDownLatch rest = stalls.get(path);
            if (body != null && rest != null) {
                out.write(body, 0, body.length / 2);
                out.flush();
                rest.await(20, TimeUnit.SECONDS);
                out.write(body, body.length / 2, body.length - body.length / 2);
            } else if (body != null) {
                out.write(body);
            }
            out.flush();
        }

        @Override
        public void close() throws IOException {
            mServer.close();
        }
    }
}
