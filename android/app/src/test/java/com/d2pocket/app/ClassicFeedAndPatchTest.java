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
            warlockOverlay(primary, mirror);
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

    private static final File PATCH = new File("Patch_D2.mpq");
    private static final PatchSetup.Found ABSENT = PatchSetup.Found.ABSENT;

    private static void setup() throws Exception {
        installFlow();
        failuresAndCancel();
        restarts();
        otherMod();
        tapWithOtherMod();
        afterTheOffer();
        lostFolderPage();
        halfCopies();
        completedCopies();
        transfers();
        digests();
    }

    private static PatchSetup begun(FakePhone phone) {
        PatchSetup setup = new PatchSetup(phone);
        check(setup.check(true) && setup.looked(ABSENT, false) == PatchSetup.Next.DOWNLOAD, "begins");
        return setup;
    }

    private static void installFlow() {
        FakePhone phone = new FakePhone();
        PatchSetup setup = new PatchSetup(phone);
        check(!setup.check(false) && setup.state() == PatchSetup.State.IDLE && !phone.due, "no originals");
        setup = begun(phone);
        check(setup.state() == PatchSetup.State.RUNNING && phone.starts == 1 && !setup.check(true), "one at a time");
        setup.downloaded(PATCH);
        check(setup.state() == PatchSetup.State.IMPORTING && !phone.held && phone.due && phone.ends == 1,
                "downloaded is not done");
        setup.installed("median");
        check(setup.state() == PatchSetup.State.DONE && phone.held && !phone.due, "installed");
        check(!new PatchSetup(phone).check(true), "a removed mod does not come back by itself");

        phone = new FakePhone();
        setup = new PatchSetup(phone);
        setup.check(true);
        check(setup.looked(PatchSetup.Found.INSTALLED, false) == PatchSetup.Next.NOTHING && phone.held
                && phone.starts == 0, "a right patch that is there");
    }

    private static void failuresAndCancel() {
        for (PatchDownloader.Failure.Kind kind : PatchDownloader.Failure.Kind.values()) {
            FakePhone phone = new FakePhone();
            PatchSetup setup = begun(phone);
            setup.failed(kind);
            check(setup.state() == PatchSetup.State.FAILED && setup.failure() == kind, kind + " failed");
            check(!setup.check(true) && !new PatchSetup(phone).check(true), kind + " no loop");
            setup.tap();
            check(setup.looked(ABSENT, true) == PatchSetup.Next.DOWNLOAD && !phone.held && phone.due, "retry");
            check(new PatchSetup(phone).due(), "a retry that the process ends is due");
        }

        FakePhone phone = new FakePhone();
        PatchSetup setup = begun(phone);
        setup.downloaded(PATCH);
        setup.failedImport("no room");
        check(setup.state() == PatchSetup.State.FAILED && setup.problem().equals("no room")
                && setup.failure() == null, "modAdd failed: not done");
        check(!setup.check(true), "and not by itself again");
        setup.tap();
        check(setup.looked(PatchSetup.Found.OWN_INCOMING, true) == PatchSetup.Next.IMPORT && phone.starts == 1,
                "retry adds what is here");

        for (boolean atImport : new boolean[] {false, true}) {
            phone = new FakePhone();
            setup = begun(phone);
            if (atImport) {
                setup.downloaded(PATCH);
            }
            setup.cancel();
            check(setup.state() == PatchSetup.State.STOPPED && phone.held && phone.ends == 1, "cancel");
            check(!new PatchSetup(phone).check(true) && !new PatchSetup(phone).takeResume(), "cancel stays");
        }
    }

    private static void restarts() {
        for (boolean atImport : new boolean[] {false, true}) {
            FakePhone phone = new FakePhone();
            PatchSetup setup = begun(phone);
            if (atImport) {
                setup.downloaded(PATCH);
            }
            // The process dies here: only what the phone keeps is left.
            PatchSetup next = new PatchSetup(phone);
            check(next.due(), "due after a restart");
            check(next.takeResume() && !next.takeResume(), "the game's start goes to the setup once");
            check(next.check(true) && next.looked(ABSENT, false) == PatchSetup.Next.DOWNLOAD, "resumes");
        }
        FakePhone phone = new FakePhone();
        PatchSetup setup = begun(phone);
        setup.dropped();
        check(setup.state() == PatchSetup.State.IDLE && !phone.held && phone.due && setup.check(true), "closed screen");
        setup.dropped();
        check(setup.check(true), "closed while looking");
    }

    private static void otherMod() {
        FakePhone phone = new FakePhone();
        PatchSetup setup = new PatchSetup(phone);
        setup.check(true);
        check(setup.looked(PatchSetup.Found.OTHER_INCOMING, false) == PatchSetup.Next.NOTHING, "put off");
        check(setup.state() == PatchSetup.State.DEFERRED && !phone.held && phone.due && phone.starts == 0,
                "not held");
        check(!setup.check(true), "no looking again while it waits");
        check(new PatchSetup(phone).check(true), "looked at again after a restart");
        setup.resolved();
        check(setup.check(true) && setup.looked(ABSENT, false) == PatchSetup.Next.DOWNLOAD, "then it starts");
    }

    private static void transfers() {
        check(PatchSetup.isCleanTransfer(false, 0, 0, false), "no characters");
        check(PatchSetup.isCleanTransfer(false, 2, 2, false), "all came");
        check(!PatchSetup.isCleanTransfer(true, 2, 0, false), "stopped before the first");
        check(!PatchSetup.isCleanTransfer(true, 2, 2, false), "stopped");
        check(!PatchSetup.isCleanTransfer(false, 2, 1, false), "skipped, refused or declined");
        check(!PatchSetup.isCleanTransfer(false, 0, 0, true), "a warning");
    }

    private static void digests() throws Exception {
        byte[] good = bytes("the patch's bytes");
        byte[] bad = bytes("the patch's byteZ");
        String sha = sha(good);
        List<String> mods = Arrays.asList("median");
        File data = folder();
        File mod = new File(data, "Mods/median/Patch_D2.mpq");
        File incoming = new File(data, "Mods/.new/Patch_D2.mpq");
        check(mod.getParentFile().mkdirs() && incoming.getParentFile().mkdirs(), "folders");
        PatchSetup setup = new PatchSetup(new FakePhone());

        Files.write(mod.toPath(), bad);
        check(setup.look(data, mods, false, false, good.length, sha) == ABSENT && setup.isUnverified("median"),
                "same size, other bytes");
        Files.write(mod.toPath(), good);
        check(setup.look(data, mods, false, false, good.length, sha) == PatchSetup.Found.INSTALLED
                && !setup.isUnverified("median"), "right bytes");
        Files.delete(mod.toPath());

        Files.write(new File(data, "Patch_D2.mpq").toPath(), good);
        check(setup.look(data, mods, false, false, good.length, sha) == PatchSetup.Found.INSTALLED, "base");
        Files.delete(new File(data, "Patch_D2.mpq").toPath());

        Files.write(incoming.toPath(), bad);
        check(setup.look(data, mods, true, false, good.length, sha) == PatchSetup.Found.OTHER_INCOMING, "other mod");
        check(setup.look(data, mods, false, true, good.length, sha) == PatchSetup.Found.OTHER_INCOMING,
                "another's half copy");
    }

    private static void completedCopies() throws Exception {
        byte[] good = bytes("the patch's bytes");
        String sha = sha(good);
        List<String> mods = new ArrayList<>();
        File data = folder();
        File source = new File(data, "Mods/.new/source");
        check(source.getParentFile().mkdirs(), "folders");
        Files.write(new File(data, "Mods/.new/Patch_D2.mpq").toPath(), good);
        File patch = new File(data, "downloaded");
        Files.write(patch.toPath(), good);
        check(patch.setLastModified(1700000000000L), "time");
        String own = PatchSetup.recordOf(patch);
        String head = "Name=x\nDataLeftOut=0\nPatchSha=" + sha + "\n";
        File extra = new File(data, "Mods/.new/d2exp.mpq");

        // {kept record, .new/source's files, a second archive on disk}
        Object[][] others = {
                {own, own + "\nFile=d2exp 9 5", true},
                {own, own + "\nFile=d2exp 9 5", false},
                {own, own, true},
                {null, own, false},
                {own + "0", own, false},
                {own, own + "0", false},
                {own, null, false},
        };
        for (Object[] other : others) {
            Files.deleteIfExists(source.toPath());
            Files.deleteIfExists(extra.toPath());
            if (other[1] != null) {
                Files.write(source.toPath(), bytes(head + other[1] + "\n"));
            }
            if ((Boolean) other[2]) {
                Files.write(extra.toPath(), bytes("expansion"));
            }
            for (boolean tap : new boolean[] {false, true}) {
                FakePhone phone = new FakePhone();
                phone.record = (String) other[0];
                PatchSetup setup = new PatchSetup(phone);
                if (tap) {
                    setup.tap();
                } else {
                    check(setup.check(true), "looks");
                }
                PatchSetup.Found found = setup.look(data, mods, true, false, good.length, sha);
                String what = Arrays.toString(other) + " tap=" + tap;
                check(found == PatchSetup.Found.OTHER_INCOMING, "not ours: " + what);
                check(setup.looked(found, tap) == (tap ? PatchSetup.Next.RESOLVE : PatchSetup.Next.NOTHING)
                        && setup.state() == PatchSetup.State.DEFERRED && phone.starts == 0, "not imported: " + what);
            }
        }

        // The download's own import, whole, after the process ended before it was added.
        Files.deleteIfExists(extra.toPath());
        Files.write(source.toPath(), bytes(head + own + "\n"));
        for (boolean tap : new boolean[] {false, true}) {
            FakePhone phone = new FakePhone();
            begun(phone).downloaded(patch);
            PatchSetup next = new PatchSetup(phone);
            if (tap) {
                next.tap();
            } else {
                check(next.check(true), "looks");
            }
            PatchSetup.Found found = next.look(data, mods, true, false, good.length, sha);
            check(found == PatchSetup.Found.OWN_INCOMING && next.looked(found, tap) == PatchSetup.Next.IMPORT,
                    "own, waiting");
            next.installed("median");
            check(next.state() == PatchSetup.State.DONE && phone.record == null, "installs");
        }
    }

    private static void tapWithOtherMod() {
        FakePhone phone = new FakePhone();
        phone.held = true;  // after a cancel, the player taps Download
        PatchSetup setup = new PatchSetup(phone);
        setup.tap();
        check(setup.looked(PatchSetup.Found.OTHER_INCOMING, true) == PatchSetup.Next.RESOLVE, "resolve first");
        check(phone.starts == 0 && setup.state() == PatchSetup.State.DEFERRED && !phone.held && phone.due,
                "nothing starts, and it stays due");
        setup.tap();
        check(setup.looked(PatchSetup.Found.OTHER_INCOMING, true) == PatchSetup.Next.RESOLVE && phone.starts == 0,
                "a second tap neither");

        setup = begun(phone = new FakePhone());
        setup.putOff();
        check(setup.state() == PatchSetup.State.DEFERRED && phone.ends == 1 && phone.due && !phone.held,
                "another mod came during the download");
    }

    private static void afterTheOffer() {
        // Not now and every end of a transfer leave through afterMod, to the choice of the game or the mods.
        for (boolean tapped : new boolean[] {false, true}) {
            FakePhone phone = new FakePhone();
            PatchSetup setup = new PatchSetup(phone);
            if (tapped) {
                setup.tap();
            } else {
                setup.check(true);
            }
            setup.looked(PatchSetup.Found.OTHER_INCOMING, tapped);
            setup.resolved();
            List<String> order = new ArrayList<>();
            PatchSetup now = setup;
            setup.afterMod(true, () -> order.add("page"), () -> order.add(now.check(true) ? "look" : "none"));
            check(order.equals(Arrays.asList("page", "look")), "looks after the page: " + order);
            check(setup.looked(ABSENT, false) == PatchSetup.Next.DOWNLOAD && phone.starts == 1, "and downloads");
        }
        FakePhone phone = new FakePhone();
        List<String> order = new ArrayList<>();
        new PatchSetup(phone).afterMod(true, () -> order.add("page"), () -> order.add("look"));
        phone.due = true;
        new PatchSetup(phone).afterMod(false, () -> order.add("page"), () -> order.add("look"));
        check(order.equals(Arrays.asList("page", "page")), "nothing due, or another way on");
    }

    private static void lostFolderPage() {
        FakePhone phone = new FakePhone();
        check(!new PatchSetup(phone).isLostImport(true, false, false), "nothing due: the folder's page");
        begun(phone).downloaded(PATCH);
        PatchSetup next = new PatchSetup(phone);
        check(next.isLostImport(true, false, false), "due: recover");
        check(!next.isLostImport(false, false, false), "another page");
        check(!next.isLostImport(true, true, false), "a live job");
        check(!next.isLostImport(true, false, true), "a record to go on with");
        phone.hold();
        check(!next.isLostImport(true, false, false), "held");
    }

    private static void halfCopies() throws Exception {
        File data = folder();
        File source = new File(data, "Mods/.new/source");
        check(source.getParentFile().mkdirs(), "folders");
        File patch = new File(data, "downloaded");
        Files.write(patch.toPath(), bytes("17 bytes of patch"));
        check(patch.setLastModified(1700000000000L), "time");
        String own = "File=patch_d2 17 " + patch.lastModified();
        check(PatchSetup.recordOf(patch).equals(own), "the line the native side writes");
        List<String> mods = new ArrayList<>();
        String head = "Name=x\nDataLeftOut=0\nPatchSha=\n";

        // Without a kept record nothing half here is ours, whatever its size and time.
        FakePhone phone = new FakePhone();
        Files.write(source.toPath(), bytes(head + own + "\n"));
        check(new PatchSetup(phone).look(data, mods, false, true, 17, SHA) == PatchSetup.Found.OTHER_INCOMING,
                "no record");

        // The import of the download begins, and the process ends during it.
        begun(phone).downloaded(patch);
        check(own.equals(phone.record), "kept before the import");
        PatchSetup next = new PatchSetup(phone);
        check(next.check(true) && next.looked(next.look(data, mods, false, true, 17, SHA), false)
                == PatchSetup.Next.DOWNLOAD, "own half copy is retried");

        for (String other : new String[] {"File=patch_d2 17 " + (patch.lastModified() + 1), "File=patch_d2 18 "
                + patch.lastModified(), own + "0", own + "\nFile=d2exp 9 5", ""}) {
            Files.write(source.toPath(), bytes(head + other + "\n"));
            for (boolean tap : new boolean[] {false, true}) {
                phone.held = false;
                PatchSetup setup = new PatchSetup(phone);
                if (tap) {
                    setup.tap();
                } else {
                    check(setup.check(true), "looks");
                }
                int starts = phone.starts;
                setup.looked(setup.look(data, mods, false, true, 17, SHA), tap);
                check(setup.state() == PatchSetup.State.DEFERRED && phone.starts == starts, "kept: " + other);
            }
        }
        Files.delete(source.toPath());
        check(!next.isOwnSource(data), "no source");

        next.look(data, mods, false, false, 17, SHA);
        check(phone.record == null, "forgotten once nothing is half here");
        phone = new FakePhone();
        PatchSetup setup = begun(phone);
        setup.downloaded(patch);
        setup.installed("median");
        check(phone.record == null, "forgotten once installed");

        setup = begun(phone = new FakePhone());
        setup.downloaded(patch);
        setup.cancel();
        check(own.equals(phone.record), "a cancel leaves the half copy, so its record stays");
        setup.abandoned();
        check(phone.record == null, "forgotten once it is removed");
    }

    private static final class FakePhone implements PatchSetup.Phone {
        boolean held;
        boolean due;
        String record;
        String verifiedOverlaySha;
        String heldOverlaySha;
        int starts;
        int ends;

        @Override
        public boolean held() {
            return held;
        }

        @Override
        public void hold() {
            held = true;
            due = false;
        }

        @Override
        public boolean due() {
            return due;
        }

        @Override
        public void note() {
            due = true;
            held = false;
        }

        @Override
        public String importRecord() {
            return record;
        }

        @Override
        public void setImportRecord(String line) {
            record = line;
        }

        @Override
        public String verifiedOverlaySha() {
            return verifiedOverlaySha;
        }

        @Override
        public void setVerifiedOverlaySha(String sha) {
            verifiedOverlaySha = sha;
        }

        @Override
        public String heldOverlaySha() {
            return heldOverlaySha;
        }

        @Override
        public void setHeldOverlaySha(String sha) {
            heldOverlaySha = sha;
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

    private static void warlockOverlay(Site primary, Site mirror) throws Exception {
        List<String> roots = Arrays.asList(primary.root, mirror.root);
        byte[] overlay = new byte[200000];
        new java.util.Random(7).nextBytes(overlay);
        String overlaySha = sha(overlay);
        String overlayPath = "classic/patches/warlock-v1/warlock_overlay.mpq";

        // 1. Backward compatibility: feed without warlockOverlay parses with null overlay and does no download.
        ClassicFeed legacyFeed = ClassicFeed.parse(FEED);
        check(legacyFeed.warlockOverlay == null, "legacy feed omits warlockOverlay");
        int beforeRequests = primary.requests.get();
        check(PatchDownloader.ensureOverlay(roots, null, folder(), (d, t) -> { }, new AtomicBoolean()) == null,
                "null overlay skips download");
        check(primary.requests.get() == beforeRequests, "null overlay makes zero requests");

        // 2. Feed parsing with warlockOverlay (default required=true, explicit required=false, and invalid rejections).
        String withOverlay = FEED.substring(0, FEED.length() - 1)
                + ",\"warlockOverlay\":{\"id\":\"warlock-v1\",\"filename\":\"warlock_overlay.mpq\","
                + "\"path\":\"" + overlayPath + "\",\"size\":" + overlay.length + ",\"sha256\":\"" + overlaySha + "\"}}";
        ClassicFeed feed = ClassicFeed.parse(withOverlay);
        check(feed.warlockOverlay != null && feed.warlockOverlay.required
                && feed.warlockOverlay.filename.equals("warlock_overlay.mpq")
                && feed.warlockOverlay.size == overlay.length
                && feed.warlockOverlay.sha256.equals(overlaySha), "overlay parsed default required");

        String optionalOverlay = withOverlay.replace("\"}}", "\",\"required\":false}}");
        check(!ClassicFeed.parse(optionalOverlay).warlockOverlay.required, "overlay parsed optional");

        for (String bad : new String[] {
                withOverlay.replace("warlock_overlay.mpq\"", "other.mpq\""),
                withOverlay.replace(overlayPath, "../evil/warlock_overlay.mpq"),
                withOverlay.replace("\"size\":" + overlay.length, "\"size\":0"),
                withOverlay.replace(overlaySha, "not-a-sha"),
                withOverlay.replace("\"}}", "\",\"required\":\"yes\"}}"),
        }) {
            rejects(bad);
        }

        // 3. Download, verify, cache skip, mirror fallback, corruption rollback, cancel & retry.
        File cacheDir = folder();
        File modDir = new File(folder(), "Mods/median");
        primary.files.put("/site/" + overlayPath, overlay);
        List<Long> progress = new ArrayList<>();
        File got = PatchDownloader.ensureOverlay(roots, feed.warlockOverlay, cacheDir,
                (done, total) -> progress.add(done), new AtomicBoolean());
        check(got.equals(new File(cacheDir, "warlock_overlay.mpq"))
                && Arrays.equals(Files.readAllBytes(got.toPath()), overlay), "overlay downloaded");
        check(progress.size() > 1 && progress.get(progress.size() - 1) == overlay.length, "overlay progress");

        int afterDownload = primary.requests.get();
        File cached = PatchDownloader.ensureOverlay(roots, feed.warlockOverlay, cacheDir,
                (d, t) -> { }, new AtomicBoolean());
        check(cached.equals(got) && primary.requests.get() == afterDownload, "verified overlay skips re-download");

        // Mirror fallback when primary lacks overlay.
        Files.delete(got.toPath());
        primary.files.remove("/site/" + overlayPath);
        mirror.files.put("/site/" + overlayPath, overlay);
        got = PatchDownloader.ensureOverlay(roots, feed.warlockOverlay, cacheDir, (d, t) -> { }, new AtomicBoolean());
        check(Arrays.equals(Files.readAllBytes(got.toPath()), overlay), "overlay mirror fallback");
        mirror.files.clear();

        // Corrupt download preserves existing valid overlay and leaves no temp files.
        byte[] oldOverlay = bytes("existing valid overlay");
        File target = new File(cacheDir, "warlock_overlay.mpq");
        Files.write(target.toPath(), oldOverlay);
        byte[] corrupt = overlay.clone();
        corrupt[13] ^= 1;
        primary.files.put("/site/" + overlayPath, corrupt);
        try {
            PatchDownloader.ensureOverlay(roots, feed.warlockOverlay, cacheDir, (d, t) -> { }, new AtomicBoolean());
            check(false, "corrupt overlay should fail");
        } catch (PatchDownloader.Failure e) {
            check(e.kind == PatchDownloader.Failure.Kind.MISMATCH, "corrupt overlay mismatch: " + e.kind);
        }
        check(Arrays.equals(Files.readAllBytes(target.toPath()), oldOverlay), "corrupt overlay preserves old file");
        check(temps(cacheDir) == 0, "no temp leftovers after corrupt overlay");

        // Cancel mid-download preserves existing file, then retry succeeds.
        primary.files.put("/site/" + overlayPath, overlay);
        AtomicBoolean cancelled = new AtomicBoolean();
        try {
            PatchDownloader.ensureOverlay(roots, feed.warlockOverlay, cacheDir, (done, total) -> {
                if (done > 0) {
                    cancelled.set(true);
                }
            }, cancelled);
            check(false, "cancel overlay");
        } catch (PatchDownloader.Failure e) {
            check(e.kind == PatchDownloader.Failure.Kind.CANCELLED, "cancel overlay kind: " + e.kind);
        }
        check(Arrays.equals(Files.readAllBytes(target.toPath()), oldOverlay), "cancel preserves old overlay");
        check(temps(cacheDir) == 0, "no temp leftovers after cancel");
        got = PatchDownloader.ensureOverlay(roots, feed.warlockOverlay, cacheDir, (d, t) -> { }, new AtomicBoolean());
        check(Arrays.equals(Files.readAllBytes(got.toPath()), overlay), "retry after cancel succeeds");

        // 4. Atomic install into Mods/<id>/warlock_overlay.mpq + corruption guard.
        File installed = PatchDownloader.installVerified(got, modDir, "warlock_overlay.mpq",
                overlay.length, overlaySha, new AtomicBoolean());
        check(installed.equals(new File(modDir, "warlock_overlay.mpq"))
                && Arrays.equals(Files.readAllBytes(installed.toPath()), overlay), "atomic install into mod dir");
        check(temps(modDir) == 0, "no temp leftovers in mod dir");

        File badSource = new File(cacheDir, "corrupt.mpq");
        Files.write(badSource.toPath(), corrupt);
        File otherModDir = new File(folder(), "Mods/other");
        otherModDir.mkdirs();
        File existingInOther = new File(otherModDir, "warlock_overlay.mpq");
        Files.write(existingInOther.toPath(), oldOverlay);
        try {
            PatchDownloader.installVerified(badSource, otherModDir, "warlock_overlay.mpq",
                    overlay.length, overlaySha, new AtomicBoolean());
            check(false, "corrupt source install should fail");
        } catch (PatchDownloader.Failure e) {
            check(e.kind == PatchDownloader.Failure.Kind.MISMATCH, "corrupt source install mismatch");
        }
        check(Arrays.equals(Files.readAllBytes(existingInOther.toPath()), oldOverlay), "install rollback preserves old");
        check(temps(otherModDir) == 0, "no temp leftovers on install rollback");

        // 5. PatchSetup.look checks both Patch_D2.mpq and required warlock_overlay.mpq.
        byte[] patchBytes = bytes("patch bytes");
        String patchSha = sha(patchBytes);
        File dataDir = folder();
        File medianDir = new File(dataDir, "Mods/median");
        check(medianDir.mkdirs(), "median dir");
        Files.write(new File(medianDir, "Patch_D2.mpq").toPath(), patchBytes);
        PatchSetup setup = new PatchSetup(new FakePhone());
        List<String> mods = Arrays.asList("median");
        check(PatchSetup.findInstalledPatchDir(dataDir, mods, patchBytes.length, patchSha).equals(medianDir),
                "findInstalledPatchDir finds mod dir");
        check(setup.look(dataDir, mods, false, false, patchBytes.length, patchSha, feed.warlockOverlay) == ABSENT,
                "missing required overlay reports ABSENT");
        check(setup.look(dataDir, mods, false, false, patchBytes.length, patchSha,
                ClassicFeed.parse(optionalOverlay).warlockOverlay) == PatchSetup.Found.INSTALLED,
                "missing optional overlay reports INSTALLED");
        Files.write(new File(medianDir, "warlock_overlay.mpq").toPath(), overlay);
        check(setup.look(dataDir, mods, false, false, patchBytes.length, patchSha, feed.warlockOverlay)
                == PatchSetup.Found.INSTALLED, "present patch + overlay reports INSTALLED");

        // 6. Upgrade from verified 1.0.1 patch (held=true) when feed arrives with required overlay.
        FakePhone upgradePhone = new FakePhone();
        PatchSetup v101 = new PatchSetup(upgradePhone);
        check(v101.check(true) && v101.looked(PatchSetup.Found.INSTALLED, false) == PatchSetup.Next.NOTHING,
                "1.0.1 patch settled without overlay");
        check(upgradePhone.held && upgradePhone.verifiedOverlaySha == null, "1.0.1 held without overlay sha");
        check(!v101.check(true, null), "no recheck without new overlay");
        // Same-process feed arrival with required overlay triggers automatic check even from State.DONE.
        check(v101.check(true, overlaySha), "new required overlay triggers from DONE");
        check(v101.looked(ABSENT, false) == PatchSetup.Next.DOWNLOAD && upgradePhone.starts == 1,
                "upgrade downloads missing required overlay");
        v101.installed("median", overlaySha);
        check(overlaySha.equals(upgradePhone.verifiedOverlaySha) && upgradePhone.heldOverlaySha == null,
                "verified overlay sha persisted");
        check(!new PatchSetup(upgradePhone).check(true, overlaySha), "verified overlay does not recheck");

        // Explicit user cancel preserves hold for that digest across restart, but allows a newer digest.
        FakePhone cancelPhone = new FakePhone();
        cancelPhone.hold();
        PatchSetup cancelSetup = new PatchSetup(cancelPhone);
        check(cancelSetup.check(true, overlaySha)
                && cancelSetup.looked(ABSENT, false) == PatchSetup.Next.DOWNLOAD, "starts overlay upgrade");
        cancelSetup.cancel();
        check(overlaySha.equals(cancelPhone.heldOverlaySha), "cancel holds overlay digest");
        check(!new PatchSetup(cancelPhone).check(true, overlaySha), "cancelled digest stays held after restart");
        String newerSha = repeat("b", 64);
        check(new PatchSetup(cancelPhone).check(true, newerSha), "newer overlay digest overrides old cancel");

        // 7. Persisted PendingOverlay survives process restart and reverifies on resume.
        File recordFile = new File(folder(), "patch-pending-overlay");
        File cachedForResume = new File(folder(), "warlock_overlay.mpq");
        Files.write(cachedForResume.toPath(), overlay);
        PatchSetup.PendingOverlay saved = new PatchSetup.PendingOverlay(cachedForResume, feed.warlockOverlay);
        PatchSetup.PendingOverlay.save(recordFile, saved);
        PatchSetup.PendingOverlay reloaded = PatchSetup.PendingOverlay.load(recordFile);
        check(reloaded != null && reloaded.file.equals(cachedForResume)
                && reloaded.spec.id.equals("warlock-v1")
                && reloaded.spec.filename.equals("warlock_overlay.mpq")
                && reloaded.spec.path.equals(overlayPath)
                && reloaded.spec.size == overlay.length
                && reloaded.spec.sha256.equals(overlaySha)
                && reloaded.spec.required, "pending overlay round-trip");
        File resumedModDir = new File(folder(), "Mods/resumed");
        File resumedInstalled = PatchDownloader.installVerified(reloaded.file, resumedModDir,
                reloaded.spec.filename, reloaded.spec.size, reloaded.spec.sha256, new AtomicBoolean());
        check(Arrays.equals(Files.readAllBytes(resumedInstalled.toPath()), overlay), "resumed overlay verified install");
        PatchSetup.PendingOverlay.save(recordFile, null);
        check(!recordFile.exists() && PatchSetup.PendingOverlay.load(recordFile) == null, "pending overlay cleared");
        Files.write(recordFile.toPath(), bytes("file=/tmp/x\nsize=notanumber\n"));
        check(PatchSetup.PendingOverlay.load(recordFile) == null, "corrupt pending overlay ignored");

        // 8. Transient feed failure during download retains the previously accepted overlay spec.
        check(PatchSetup.resolveOverlay(null, feed.warlockOverlay) == feed.warlockOverlay,
                "transient feed failure retains known required overlay");
        check(PatchSetup.resolveOverlay(legacyFeed, feed.warlockOverlay) == null,
                "successful feed without overlay clears fallback");
        check(setup.targetOverlay() == feed.warlockOverlay,
                "PatchSetup records accepted overlay spec for download handoff");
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
