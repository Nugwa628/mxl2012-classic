// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.concurrent.atomic.AtomicBoolean;

/** The download of the Median XL patch: one at a time, in the process, so the screen may come and go. */
final class PatchJob {
    private static PatchJob sCurrent;
    private static PatchSetup sSetup;
    private static volatile PatchSetup.PendingOverlay sPendingOverlay;
    private static final Object FOLDER_LOCK = new Object();  // a cancelled worker ends before the next one starts

    private final AtomicBoolean mCancelled = new AtomicBoolean();
    private volatile boolean mRunning = true;
    private volatile long mBytes = -1;  // -1: nothing is coming yet
    private volatile long mTotalBytes = PatchDownloader.DEFAULT_PATCH_SIZE;
    private volatile String mCurrentFile = PatchDownloader.DEFAULT_PATCH_FILENAME;
    private volatile File mFile;
    private volatile File mOverlayFile;
    private volatile ClassicFeed.Overlay mOverlaySpec;
    private volatile PatchDownloader.Failure.Kind mFailure;

    private PatchJob() {
    }

    static PatchJob current() {
        return sCurrent;
    }

    private static File pendingOverlayRecord(Context context) {
        return new File(context.getApplicationContext().getNoBackupFilesDir(), "patch-pending-overlay");
    }

    static PatchSetup.PendingOverlay pendingOverlay(Context context) {
        PatchSetup.PendingOverlay mem = sPendingOverlay;
        if (mem != null) {
            return mem;
        }
        PatchSetup.PendingOverlay disk = PatchSetup.PendingOverlay.load(pendingOverlayRecord(context));
        sPendingOverlay = disk;
        return disk;
    }

    static void clearPendingOverlay(Context context) {
        sPendingOverlay = null;
        try {
            PatchSetup.PendingOverlay.save(pendingOverlayRecord(context), null);
        } catch (IOException e) {
            Log.w("PatchJob", "could not clear pending overlay record", e);
        }
    }

    private static String readText(File file) {
        try {
            return file.exists() ? new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8).trim() : null;
        } catch (IOException e) {
            return null;
        }
    }

    private static void writeText(File file, String value) {
        try {
            if (value == null || value.isEmpty()) {
                Files.deleteIfExists(file.toPath());
            } else {
                Files.write(file.toPath(), value.getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException e) {
            Log.w("PatchJob", "could not save " + file.getName(), e);
        }
    }

    /** The process's one, over the download here. */
    static PatchSetup setup(Context context) {
        if (sSetup == null) {
            Context app = context.getApplicationContext();
            File dir = app.getNoBackupFilesDir();  // a new phone starts afresh
            File held = new File(dir, "patch-held");
            File due = new File(dir, "patch-due");
            File record = new File(dir, "patch-import");
            File verifiedOverlay = new File(dir, "patch-overlay-sha");
            File heldOverlay = new File(dir, "patch-overlay-held");
            sSetup = new PatchSetup(new PatchSetup.Phone() {
                @Override
                public boolean held() {
                    return held.exists();
                }

                @Override
                public void hold() {
                    set(held, true);
                    set(due, false);
                }

                @Override
                public boolean due() {
                    return due.exists();
                }

                @Override
                public void note() {
                    set(due, true);
                    set(held, false);
                }

                @Override
                public String importRecord() {
                    try {
                        return record.exists() ? new String(Files.readAllBytes(record.toPath()), StandardCharsets.UTF_8)
                                : null;
                    } catch (IOException e) {
                        Log.w("PatchJob", "a half copy of the patch counts as another's", e);
                        return null;
                    }
                }

                @Override
                public void setImportRecord(String line) {
                    try {
                        if (line == null) {
                            Files.deleteIfExists(record.toPath());
                        } else {
                            Files.write(record.toPath(), line.getBytes(StandardCharsets.UTF_8));
                        }
                    } catch (IOException e) {
                        Log.w("PatchJob", "a half copy of the patch may count as another's", e);
                    }
                }

                @Override
                public String verifiedOverlaySha() {
                    return readText(verifiedOverlay);
                }

                @Override
                public void setVerifiedOverlaySha(String sha) {
                    writeText(verifiedOverlay, sha);
                }

                @Override
                public String heldOverlaySha() {
                    return readText(heldOverlay);
                }

                @Override
                public void setHeldOverlaySha(String sha) {
                    writeText(heldOverlay, sha);
                }

                @Override
                public void startDownload() {
                    ClassicFeed.Overlay known = sSetup != null ? sSetup.targetOverlay() : null;
                    if (known == null) {
                        ClassicFeed feed = UpdateNotice.feed();
                        known = feed != null ? feed.warlockOverlay : null;
                    }
                    start(app, known);
                }

                @Override
                public void endDownload() {
                    cancel();
                }
            });
        }
        return sSetup;
    }

    static void start(Context context) {
        ClassicFeed.Overlay known = sSetup != null ? sSetup.targetOverlay() : null;
        if (known == null) {
            ClassicFeed feed = UpdateNotice.feed();
            known = feed != null ? feed.warlockOverlay : null;
        }
        start(context, known);
    }

    static void start(Context context, ClassicFeed.Overlay fallbackOverlay) {
        if (sCurrent != null && sCurrent.mRunning) {
            return;
        }
        Context app = context.getApplicationContext();
        File cache = app.getExternalCacheDir();
        File dir = new File(cache != null ? cache : app.getCacheDir(), "median-patch");
        File pendingRecord = pendingOverlayRecord(app);
        PatchJob job = new PatchJob();
        sCurrent = job;
        clearPendingOverlay(app);
        Thread thread = new Thread(() -> job.run(dir, pendingRecord, fallbackOverlay), "patch");
        thread.setDaemon(true);
        thread.start();
    }

    private static void set(File mark, boolean there) {
        try {
            if (there) {
                mark.createNewFile();
            } else {
                Files.deleteIfExists(mark.toPath());
            }
        } catch (IOException e) {
            Log.w("PatchJob", "the next start of the app may not know of the patch: " + mark.getName(), e);
        }
    }

    static void cancel() {
        if (sCurrent != null) {
            sCurrent.mCancelled.set(true);
            sCurrent = null;
        }
    }

    private void run(File dir, File pendingRecord, ClassicFeed.Overlay fallbackOverlay) {
        try {
            synchronized (FOLDER_LOCK) {
                if (!mCancelled.get()) {
                    fetch(dir, pendingRecord, fallbackOverlay);
                }
            }
        } finally {
            mRunning = false;
        }
    }

    private void fetch(File dir, File pendingRecord, ClassicFeed.Overlay fallbackOverlay) {
        try {
            ClassicFeed feed = null;
            try {
                feed = ClassicFeed.fetch(ClassicFeed.SITE_ROOTS);
            } catch (IOException e) {
                // Retain the previously accepted overlay spec across transient feed fetch failures.
            }
            ClassicFeed.Overlay overlay = PatchSetup.resolveOverlay(feed, fallbackOverlay);
            long patchSize = PatchDownloader.DEFAULT_PATCH_SIZE;
            long totalSize = patchSize + (overlay != null ? overlay.size : 0);
            mTotalBytes = totalSize;

            File file = new File(dir, PatchDownloader.DEFAULT_PATCH_FILENAME);
            mCurrentFile = PatchDownloader.DEFAULT_PATCH_FILENAME;
            // One that came in before and was not added yet.
            if (!PatchDownloader.verifyInstalledPatch(file, patchSize,
                    PatchDownloader.DEFAULT_PATCH_SHA256, mCancelled)) {
                if (mCancelled.get()) {
                    return;
                }
                file = PatchDownloader.download(ClassicFeed.SITE_ROOTS, PatchDownloader.pathFor(feed), dir,
                        PatchDownloader.DEFAULT_PATCH_FILENAME, patchSize,
                        PatchDownloader.DEFAULT_PATCH_SHA256, (done, total) -> mBytes = done, mCancelled);
            } else {
                mBytes = patchSize;
            }
            File overlayFile = null;
            if (overlay != null && !mCancelled.get()) {
                mCurrentFile = overlay.filename;
                try {
                    overlayFile = PatchDownloader.ensureOverlay(ClassicFeed.SITE_ROOTS, overlay, dir,
                            (done, total) -> mBytes = patchSize + done, mCancelled);
                } catch (PatchDownloader.Failure e) {
                    if (overlay.required || e.kind == PatchDownloader.Failure.Kind.CANCELLED) {
                        throw e;
                    }
                    Log.w("PatchJob", "optional overlay download failed: " + e.getMessage());
                }
            }
            if (!mCancelled.get()) {
                mOverlaySpec = overlay;
                mOverlayFile = overlayFile;
                PatchSetup.PendingOverlay pending = overlay != null && overlayFile != null
                        ? new PatchSetup.PendingOverlay(overlayFile, overlay) : null;
                sPendingOverlay = pending;
                try {
                    PatchSetup.PendingOverlay.save(pendingRecord, pending);
                } catch (IOException e) {
                    Log.w("PatchJob", "could not persist pending overlay", e);
                }
                mFile = file;
            }
        } catch (PatchDownloader.Failure e) {
            mFailure = e.kind;
        }
    }

    boolean isRunning() {
        return mRunning;
    }

    long bytes() {
        return mBytes;
    }

    long totalBytes() {
        return mTotalBytes;
    }

    String currentFile() {
        return mCurrentFile;
    }

    /** The verified file once it is over; null when it failed. */
    File file() {
        return mFile;
    }

    File overlayFile() {
        return mOverlayFile;
    }

    ClassicFeed.Overlay overlaySpec() {
        return mOverlaySpec;
    }

    PatchDownloader.Failure.Kind failure() {
        return mFailure;
    }
}
