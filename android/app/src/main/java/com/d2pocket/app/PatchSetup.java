// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;

/**
 * The way to the verified patch as a mod: a look at the files, the download, the import. Only an installed mod whose
 * bytes are right settles it for good; a failure or a cancel holds it until the player's tap.
 */
final class PatchSetup {
    enum State { IDLE, CHECKING, DEFERRED, RUNNING, IMPORTING, FAILED, STOPPED, DONE }

    /** What the files say. */
    enum Found { INSTALLED, OWN_INCOMING, OTHER_INCOMING, ABSENT }

    enum Next { NOTHING, DOWNLOAD, IMPORT, RESOLVE }  // RESOLVE: the player deals with the other mod

    /** Persisted downloaded overlay awaiting patch import completion across process restarts. */
    static final class PendingOverlay {
        final File file;
        final ClassicFeed.Overlay spec;

        PendingOverlay(File file, ClassicFeed.Overlay spec) {
            this.file = file;
            this.spec = spec;
        }

        String serialize() {
            return "file=" + file.getAbsolutePath() + "\n"
                    + "id=" + spec.id + "\n"
                    + "filename=" + spec.filename + "\n"
                    + "path=" + spec.path + "\n"
                    + "size=" + spec.size + "\n"
                    + "sha256=" + spec.sha256 + "\n"
                    + "required=" + spec.required + "\n";
        }

        static PendingOverlay parse(String text) {
            if (text == null || text.isEmpty()) {
                return null;
            }
            String filePath = null, id = null, filename = null, path = null, sha = null;
            long size = -1;
            boolean required = true;
            for (String line : text.split("\n")) {
                int eq = line.indexOf('=');
                if (eq <= 0) {
                    continue;
                }
                String key = line.substring(0, eq);
                String val = line.substring(eq + 1).trim();
                switch (key) {
                    case "file": filePath = val; break;
                    case "id": id = val; break;
                    case "filename": filename = val; break;
                    case "path": path = val; break;
                    case "sha256": sha = val; break;
                    case "size":
                        try {
                            size = Long.parseLong(val);
                        } catch (NumberFormatException e) {
                            return null;
                        }
                        break;
                    case "required": required = Boolean.parseBoolean(val); break;
                    default: break;
                }
            }
            if (filePath == null || filePath.isEmpty() || id == null || id.isEmpty()
                    || filename == null || !PatchDownloader.isFileName(filename)
                    || path == null || !CdnHttp.isSafePath(path)
                    || size <= 0 || !PatchDownloader.isSha256(sha)) {
                return null;
            }
            ClassicFeed.Overlay spec = new ClassicFeed.Overlay();
            spec.id = id;
            spec.filename = filename;
            spec.path = path;
            spec.size = size;
            spec.sha256 = sha;
            spec.required = required;
            return new PendingOverlay(new File(filePath), spec);
        }

        static void save(File recordFile, PendingOverlay pending) throws IOException {
            if (pending == null) {
                Files.deleteIfExists(recordFile.toPath());
                return;
            }
            File parent = recordFile.getParentFile();
            if (parent != null) {
                parent.mkdirs();
            }
            File tmp = new File(parent, recordFile.getName() + ".tmp");
            Files.write(tmp.toPath(), pending.serialize().getBytes(StandardCharsets.UTF_8));
            if (!tmp.renameTo(recordFile)) {
                Files.write(recordFile.toPath(), pending.serialize().getBytes(StandardCharsets.UTF_8));
                tmp.delete();
            }
        }

        static PendingOverlay load(File recordFile) {
            if (!recordFile.isFile()) {
                return null;
            }
            try {
                return parse(new String(Files.readAllBytes(recordFile.toPath()), StandardCharsets.UTF_8));
            } catch (IOException e) {
                return null;
            }
        }
    }

    /** What this needs of the phone; all but the download outlives the process. */
    interface Phone {
        boolean held();
        void hold();                    // and nothing is due any more
        boolean due();                  // one was begun or put off, and has not ended
        void note();                    // due from now on, and not held
        String importRecord();          // of the download's import that may be half in .new; null for none
        void setImportRecord(String record);
        String verifiedOverlaySha();    // last verified required overlay SHA-256; null for none
        void setVerifiedOverlaySha(String sha);
        String heldOverlaySha();        // required overlay SHA-256 held after cancel/failure; null for none
        void setHeldOverlaySha(String sha);
        void startDownload();
        void endDownload();
    }

    private final Phone mPhone;
    private final Set<String> mUnverified = ConcurrentHashMap.newKeySet();
    private State mState = State.IDLE;
    private PatchDownloader.Failure.Kind mFailure;
    private String mProblem;
    private boolean mResumeTaken;
    private volatile String mTargetOverlaySha;
    private volatile ClassicFeed.Overlay mTargetOverlay;

    PatchSetup(Phone phone) {
        mPhone = phone;
    }

    ClassicFeed.Overlay targetOverlay() {
        return mTargetOverlay;
    }

    static ClassicFeed.Overlay resolveOverlay(ClassicFeed freshFeed, ClassicFeed.Overlay fallbackOverlay) {
        return freshFeed != null ? freshFeed.warlockOverlay : fallbackOverlay;
    }

    State state() {
        return mState;
    }

    /** Why the download failed; null when it was the import. */
    PatchDownloader.Failure.Kind failure() {
        return mFailure;
    }

    /** Why the import failed. */
    String problem() {
        return mProblem;
    }

    /** Cheap, so it can be asked at every look. */
    boolean mayStartByItself() {
        return mayStartByItself(null);
    }

    boolean mayStartByItself(String requiredOverlaySha) {
        if (mState == State.IDLE) {
            return !mPhone.held() || needsOverlayUpgrade(requiredOverlaySha);
        }
        return mState == State.DONE && needsOverlayUpgrade(requiredOverlaySha);
    }

    boolean needsOverlayUpgrade(String requiredOverlaySha) {
        if (requiredOverlaySha == null) {
            return false;
        }
        return !requiredOverlaySha.equalsIgnoreCase(mPhone.verifiedOverlaySha())
                && !requiredOverlaySha.equalsIgnoreCase(mPhone.heldOverlaySha());
    }

    boolean due() {
        return !mPhone.held() && mPhone.due();
    }

    /** For the game's start: true once in a process when one is due, so that the game can still be chosen after it. */
    boolean takeResume() {
        if (mResumeTaken || !due()) {
            return false;
        }
        mResumeTaken = true;
        return true;
    }

    /** True: the files are to be looked at, and looked comes next. */
    boolean check(boolean originals) {
        return check(originals, null);
    }

    boolean check(boolean originals, String requiredOverlaySha) {
        if (!originals || !mayStartByItself(requiredOverlaySha)) {
            return false;
        }
        mTargetOverlaySha = requiredOverlaySha;
        mState = State.CHECKING;
        return true;
    }

    /** The player's Download or Try again; looked comes next. */
    void tap() {
        tap(null);
    }

    void tap(String requiredOverlaySha) {
        if (mState != State.RUNNING) {
            mTargetOverlaySha = requiredOverlaySha;
            mState = State.CHECKING;
            mFailure = null;
            mProblem = null;
        }
    }

    /** Reads whole archives, so not for the UI thread. mods: the installed ones. */
    Found look(File dataDir, List<String> mods, boolean pending, boolean coming, long size, String sha) {
        return look(dataDir, mods, pending, coming, size, sha, null);
    }

    Found look(File dataDir, List<String> mods, boolean pending, boolean coming, long size, String sha,
            ClassicFeed.Overlay overlay) {
        if (overlay != null) {
            mTargetOverlay = overlay;
            if (overlay.required) {
                mTargetOverlaySha = overlay.sha256;
            }
        }
        boolean installed = isRight(dataDir, size, sha) && overlayReady(dataDir, overlay);
        for (String id : mods) {
            File modDir = new File(dataDir, "Mods/" + id);
            if (isRight(modDir, size, sha)) {
                mUnverified.remove(id);
                if (overlayReady(modDir, overlay)) {
                    installed = true;
                }
            } else {
                mUnverified.add(id);
            }
        }
        if (installed) {
            return Found.INSTALLED;
        }
        if (pending) {
            return isOwnSource(dataDir) && isRight(new File(dataDir, "Mods/.new"), size, sha)
                    ? Found.OWN_INCOMING : Found.OTHER_INCOMING;
        }
        if (coming) {
            return isOwnSource(dataDir) ? Found.ABSENT : Found.OTHER_INCOMING;
        }
        mPhone.setImportRecord(null);  // nothing is half here any more
        return Found.ABSENT;
    }

    /** The mod directory (or base dataDir) holding the verified patch, or null if absent. */
    static File findInstalledPatchDir(File dataDir, List<String> mods, long size, String sha) {
        for (String id : mods) {
            File modDir = new File(dataDir, "Mods/" + id);
            if (isRight(modDir, size, sha)) {
                return modDir;
            }
        }
        return isRight(dataDir, size, sha) ? dataDir : null;
    }

    private static boolean overlayReady(File dir, ClassicFeed.Overlay overlay) {
        if (overlay == null || !overlay.required) {
            return true;
        }
        return PatchDownloader.verifyInstalledPatch(new File(dir, overlay.filename), overlay.size, overlay.sha256);
    }

    /** The line that .new/source gets for the import of this file (WriteSource in ModLibrary.cpp). */
    static String recordOf(File patch) {
        return "File=patch_d2 " + patch.length() + " " + patch.lastModified();
    }

    /** Whether .new holds, whole or half, only the very file whose import the download began. */
    boolean isOwnSource(File dataDir) {
        String own = mPhone.importRecord();
        if (own == null) {
            return false;
        }
        String[] here = new File(dataDir, "Mods/.new").list();
        if (here == null) {
            return false;
        }
        for (String name : here) {
            if (name.toLowerCase(Locale.ROOT).endsWith(".mpq")
                    && !name.equalsIgnoreCase(PatchDownloader.DEFAULT_PATCH_FILENAME)) {
                return false;  // an import would add or delete it
            }
        }
        List<String> files = new ArrayList<>();
        try {
            for (String line : Files.readAllLines(new File(dataDir, "Mods/.new/source").toPath())) {
                if (line.startsWith("File=")) {
                    files.add(line);
                }
            }
        } catch (IOException e) {
            return false;  // not known as ours, so it stays
        }
        return files.equals(Collections.singletonList(own));
    }

    private static boolean isRight(File dir, long size, String sha) {
        return PatchDownloader.verifyInstalledPatch(new File(dir, PatchDownloader.DEFAULT_PATCH_FILENAME), size, sha);
    }

    /** Whether the look found that this mod's archive is not the patch, whatever its mod.ini says. */
    boolean isUnverified(String mod) {
        return mUnverified.contains(mod);
    }

    Next looked(Found found, boolean byTap) {
        if (mState != State.CHECKING) {
            return Next.NOTHING;
        }
        if (found == Found.INSTALLED) {
            installed();
            return Next.NOTHING;
        }
        if (found == Found.OWN_INCOMING) {
            mState = State.IMPORTING;
            if (byTap) {
                mPhone.setHeldOverlaySha(null);
            }
            mPhone.note();
            return Next.IMPORT;
        }
        // An import would delete the other mod, so not even the player's tap starts one.
        if (found == Found.OTHER_INCOMING) {
            mState = State.DEFERRED;
            if (byTap) {
                mPhone.setHeldOverlaySha(null);
            }
            mPhone.note();
            return byTap ? Next.RESOLVE : Next.NOTHING;
        }
        mState = State.RUNNING;
        if (byTap) {
            mPhone.setHeldOverlaySha(null);
        }
        mPhone.note();
        mPhone.startDownload();
        return Next.DOWNLOAD;
    }

    /** Another mod has come while the download ran. */
    void putOff() {
        if (mState == State.RUNNING) {
            mPhone.endDownload();
            mState = State.DEFERRED;
        }
    }

    /** Where setup goes on after a mod: the page first, so that a look that finds nothing leaves it there. */
    void afterMod(boolean toGames, Runnable page, Runnable look) {
        page.run();
        if (toGames && due()) {
            look.run();
        }
    }

    /** A folder page from before the process ended, with no job and no record: the download's import was lost. */
    boolean isLostImport(boolean folderPage, boolean liveJob, boolean record) {
        return folderPage && !liveJob && !record && mayStartByItself() && due();
    }

    /** The downloaded patch's import is gone from .new, with nothing left of it. */
    void abandoned() {
        mPhone.setImportRecord(null);
    }

    /** The mod that was waiting is added or gone. */
    void resolved() {
        if (mState == State.DEFERRED) {
            mState = State.IDLE;
        }
    }

    /** Before the import of the downloaded file starts. */
    void downloaded(File patch) {
        if (mState == State.RUNNING) {
            mPhone.setImportRecord(recordOf(patch));
            mState = State.IMPORTING;
            mPhone.endDownload();
        }
    }

    /** The mod library has the patch, and its bytes are right. */
    void installed() {
        installed(null, mTargetOverlaySha);
    }

    void installed(String mod) {
        installed(mod, mTargetOverlaySha);
    }

    void installed(String mod, String overlaySha) {
        if (mod != null) {
            mUnverified.remove(mod);
        }
        if (mState == State.RUNNING) {
            mPhone.endDownload();
        }
        mState = State.DONE;
        mPhone.setImportRecord(null);
        if (overlaySha != null) {
            mPhone.setVerifiedOverlaySha(overlaySha);
            mPhone.setHeldOverlaySha(null);
        }
        mTargetOverlaySha = null;
        mPhone.hold();
    }

    /** The player's Cancel. */
    void cancel() {
        if (isUnderWay()) {
            end(State.STOPPED);
        }
    }

    void failed(PatchDownloader.Failure.Kind kind) {
        if (mState == State.RUNNING) {
            mFailure = kind;
            mProblem = null;
            end(State.FAILED);
        }
    }

    void failedImport(String problem) {
        if (mState == State.IMPORTING) {
            mFailure = null;
            mProblem = problem;
            end(State.FAILED);
        }
    }

    /** The setup screen closes: nobody said no, so what is cut off here stays due. */
    void dropped() {
        if (isUnderWay()) {
            if (mState == State.RUNNING) {
                mPhone.endDownload();
            }
            mState = State.IDLE;
        }
    }

    /** Whether all characters of a folder came over, with nothing to tell of them. */
    static boolean isCleanTransfer(boolean stopped, int characters, int taken, boolean warned) {
        return !stopped && !warned && taken == characters;
    }

    private boolean isUnderWay() {
        return mState == State.CHECKING || mState == State.RUNNING || mState == State.IMPORTING;
    }

    private void end(State state) {
        if (mState == State.RUNNING) {
            mPhone.endDownload();
        }
        mState = state;
        if (mTargetOverlaySha != null) {
            mPhone.setHeldOverlaySha(mTargetOverlaySha);
        }
        mPhone.hold();
    }
}
