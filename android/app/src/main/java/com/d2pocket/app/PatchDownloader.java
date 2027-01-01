// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/** Downloads a patch, and puts it in place only when its size and SHA-256 are exactly the expected ones. */
final class PatchDownloader {
    static final String DEFAULT_PATCH_ID = "median-v005";
    static final String DEFAULT_PATCH_FILENAME = "Patch_D2.mpq";
    static final String DEFAULT_PATCH_PATH = "classic/patches/median-v005/Patch_D2.mpq";
    static final long DEFAULT_PATCH_SIZE = 168375551L;
    static final String DEFAULT_PATCH_SHA256 = "5a9da6ea9aa0cf229a011407a1ece89f56652fb7079c4328ffb4e6b7696b1f9b";
    static final String DEFAULT_OVERLAY_FILENAME = "warlock_overlay.mpq";

    static final String TEMP_SUFFIX = ".download.tmp";
    private static final int READ_MS = 30000;
    private static final int PART = 1 << 16;

    interface ProgressListener {
        void onProgress(long downloadedBytes, long totalBytes);
    }

    static final class Failure extends IOException {
        /** NETWORK is the only one after which the next site is asked. */
        enum Kind { INVALID, NETWORK, MISMATCH, NO_SPACE, STORAGE, CANCELLED }

        final Kind kind;

        Failure(Kind kind, String message) {
            super(message);
            this.kind = kind;
        }
    }

    private PatchDownloader() {
    }

    static boolean isFileName(String name) {
        return CdnHttp.isSafePath(name) && name.indexOf('/') < 0;
    }

    static boolean isSha256(String sha) {
        return sha != null && sha.matches("[0-9a-fA-F]{64}");
    }

    /** The feed's path when it names the very patch this app knows, else the pinned one. */
    static String pathFor(ClassicFeed feed) {
        ClassicFeed.Patch patch = feed == null ? null : feed.patch;
        boolean same = patch != null && patch.filename.equals(DEFAULT_PATCH_FILENAME)
                && patch.size == DEFAULT_PATCH_SIZE && patch.sha256.equalsIgnoreCase(DEFAULT_PATCH_SHA256);
        return same ? patch.path : DEFAULT_PATCH_PATH;
    }

    /** destDir/filename, replaced only by a whole and right file; on any failure it stays as it was. */
    static File download(List<String> roots, String path, File destDir, String filename, long size, String sha256,
            ProgressListener progress, AtomicBoolean cancelled) throws Failure {
        if (!CdnHttp.isSafePath(path) || !isFileName(filename) || size <= 0 || !isSha256(sha256)) {
            throw new Failure(Failure.Kind.INVALID, "bad patch description");
        }
        check(cancelled);
        if (!destDir.isDirectory() && !destDir.mkdirs()) {
            throw new Failure(Failure.Kind.STORAGE, "no download folder");
        }
        long free = destDir.getUsableSpace();
        if (free > 0 && free < size) {
            throw new Failure(Failure.Kind.NO_SPACE, "not enough room");
        }
        Failure last = new Failure(Failure.Kind.NETWORK, "no site to ask");
        for (String root : roots) {
            try {
                return from(CdnHttp.join(root, path), roots, destDir, filename, size, sha256, progress, cancelled);
            } catch (Failure e) {
                if (e.kind != Failure.Kind.NETWORK) {
                    throw e;
                }
                last = e;
            }
        }
        throw last;
    }

    private static File from(String url, List<String> roots, File destDir, String filename, long size, String sha256,
            ProgressListener progress, AtomicBoolean cancelled) throws Failure {
        check(cancelled);
        File temp;
        try {
            temp = File.createTempFile(filename + ".", TEMP_SUFFIX, destDir);
        } catch (IOException e) {
            throw new Failure(Failure.Kind.STORAGE, e.getMessage());
        }
        HttpURLConnection connection = null;
        try {
            MessageDigest digest = sha();
            long got = 0;
            connection = CdnHttp.open(url, READ_MS, roots);
            try (InputStream in = connection.getInputStream(); FileOutputStream out = new FileOutputStream(temp)) {
                byte[] part = new byte[PART];
                progress.onProgress(0, size);
                for (int count; (count = in.read(part)) >= 0; ) {
                    check(cancelled);
                    got += count;
                    if (got > size) {
                        throw new Failure(Failure.Kind.MISMATCH, "longer than expected");
                    }
                    digest.update(part, 0, count);
                    try {
                        out.write(part, 0, count);
                    } catch (IOException e) {
                        throw writeFailure(destDir, e);
                    }
                    progress.onProgress(got, size);
                }
                try {
                    out.getFD().sync();
                } catch (IOException e) {
                    throw writeFailure(destDir, e);
                }
            }
            check(cancelled);
            if (got < size) {
                throw new Failure(Failure.Kind.NETWORK, "shorter than expected");
            }
            if (!hex(digest.digest()).equalsIgnoreCase(sha256)) {
                throw new Failure(Failure.Kind.MISMATCH, "wrong SHA-256");
            }
            File whole = new File(destDir, filename);
            check(cancelled);
            try {
                move(temp, whole);
            } catch (IOException e) {
                throw new Failure(Failure.Kind.STORAGE, e.getMessage());
            }
            return whole;
        } catch (Failure e) {
            throw e;
        } catch (IOException e) {
            check(cancelled);
            throw new Failure(Failure.Kind.NETWORK, e.getMessage());
        } finally {
            if (connection != null) {
                connection.disconnect();
            }
            temp.delete();  // gone already when it was moved
        }
    }

    /** Downloads overlay into destDir unless an already-verified copy is present; null when feed omits it. */
    static File ensureOverlay(List<String> roots, ClassicFeed.Overlay overlay, File destDir,
            ProgressListener progress, AtomicBoolean cancelled) throws Failure {
        if (overlay == null) {
            return null;
        }
        check(cancelled);
        File target = new File(destDir, overlay.filename);
        if (verifyInstalledPatch(target, overlay.size, overlay.sha256, cancelled)) {
            progress.onProgress(overlay.size, overlay.size);
            return target;
        }
        check(cancelled);
        return download(roots, overlay.path, destDir, overlay.filename, overlay.size, overlay.sha256,
                progress, cancelled);
    }

    /** Copies a verified file into destDir/filename via temp + SHA-256 verify + atomic rename. */
    static File installVerified(File source, File destDir, String filename, long expectedSize, String expectedSha256,
            AtomicBoolean cancelled) throws Failure {
        if (source == null || !isFileName(filename) || expectedSize <= 0 || !isSha256(expectedSha256)) {
            throw new Failure(Failure.Kind.INVALID, "bad overlay description");
        }
        check(cancelled);
        File target = new File(destDir, filename);
        if (verifyInstalledPatch(target, expectedSize, expectedSha256, cancelled)) {
            return target;
        }
        check(cancelled);
        if (!destDir.isDirectory() && !destDir.mkdirs()) {
            throw new Failure(Failure.Kind.STORAGE, "no target folder");
        }
        long free = destDir.getUsableSpace();
        if (free > 0 && free < expectedSize) {
            throw new Failure(Failure.Kind.NO_SPACE, "not enough room");
        }
        File temp;
        try {
            temp = File.createTempFile(filename + ".", TEMP_SUFFIX, destDir);
        } catch (IOException e) {
            throw new Failure(Failure.Kind.STORAGE, e.getMessage());
        }
        try {
            MessageDigest digest = sha();
            long got = 0;
            try (InputStream in = new FileInputStream(source); FileOutputStream out = new FileOutputStream(temp)) {
                byte[] part = new byte[PART];
                for (int count; (count = in.read(part)) >= 0; ) {
                    check(cancelled);
                    got += count;
                    if (got > expectedSize) {
                        throw new Failure(Failure.Kind.MISMATCH, "longer than expected");
                    }
                    digest.update(part, 0, count);
                    try {
                        out.write(part, 0, count);
                    } catch (IOException e) {
                        throw writeFailure(destDir, e);
                    }
                }
                try {
                    out.getFD().sync();
                } catch (IOException e) {
                    throw writeFailure(destDir, e);
                }
            }
            check(cancelled);
            if (got != expectedSize || !hex(digest.digest()).equalsIgnoreCase(expectedSha256)) {
                throw new Failure(Failure.Kind.MISMATCH, "wrong SHA-256");
            }
            check(cancelled);
            move(temp, target);
            return target;
        } catch (Failure e) {
            throw e;
        } catch (IOException e) {
            check(cancelled);
            throw new Failure(Failure.Kind.STORAGE, e.getMessage());
        } finally {
            temp.delete();
        }
    }

    /** Whether the file is there with exactly this size and SHA-256; reads all of it. */
    static boolean verifyInstalledPatch(File file, long expectedSize, String expectedSha256) {
        return verifyInstalledPatch(file, expectedSize, expectedSha256, new AtomicBoolean());
    }

    static boolean verifyInstalledPatch(File file, long expectedSize, String expectedSha256, AtomicBoolean cancelled) {
        if (!file.isFile() || file.length() != expectedSize) {
            return false;
        }
        try (InputStream in = new FileInputStream(file)) {
            MessageDigest digest = sha();
            byte[] part = new byte[PART];
            for (int count; (count = in.read(part)) >= 0; ) {
                if (cancelled.get()) {
                    return false;
                }
                digest.update(part, 0, count);
            }
            return hex(digest.digest()).equalsIgnoreCase(expectedSha256);
        } catch (IOException e) {
            return false;
        }
    }

    private static void move(File from, File to) throws IOException {
        Files.move(from.toPath(), to.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
    }

    private static Failure writeFailure(File dir, IOException e) {
        return new Failure(dir.getUsableSpace() < PART ? Failure.Kind.NO_SPACE : Failure.Kind.STORAGE, e.getMessage());
    }

    private static void check(AtomicBoolean cancelled) throws Failure {
        if (cancelled.get()) {
            throw new Failure(Failure.Kind.CANCELLED, "cancelled");
        }
    }

    private static MessageDigest sha() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }

    private static String hex(byte[] bytes) {
        StringBuilder out = new StringBuilder();
        for (byte b : bytes) {
            out.append(Character.forDigit((b >> 4) & 15, 16)).append(Character.forDigit(b & 15, 16));
        }
        return out.toString();
    }
}
