// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

/** When the patch is downloaded: by itself once, when setup has the originals; after an end only on the player's tap. */
final class PatchSetup {
    enum State { IDLE, RUNNING, FAILED, STOPPED, DONE }

    /** What this needs of the phone. */
    interface Phone {
        boolean held();  // whether a download has ended here before, or none was needed
        void hold();
        void startDownload();
        void endDownload();
    }

    private final Phone mPhone;
    private State mState = State.IDLE;
    private PatchDownloader.Failure.Kind mFailure;

    PatchSetup(Phone phone) {
        mPhone = phone;
    }

    State state() {
        return mState;
    }

    /** Why it is FAILED. */
    PatchDownloader.Failure.Kind failure() {
        return mFailure;
    }

    /** Cheap, so it can be asked at every look, before what takes long. */
    boolean mayStartByItself() {
        return mState == State.IDLE && !mPhone.held();
    }

    /** True when it has started. A patch that is there settles it for good. */
    boolean startByItself(boolean originals, boolean patchThere) {
        if (!originals || !mayStartByItself()) {
            return false;
        }
        if (patchThere) {
            mPhone.hold();
            return false;
        }
        start();
        return true;
    }

    /** The player's Download or Try again. */
    void start() {
        mState = State.RUNNING;
        mFailure = null;
        mPhone.startDownload();
    }

    /** The player's Cancel. */
    void cancel() {
        end(State.STOPPED);
    }

    void failed(PatchDownloader.Failure.Kind kind) {
        mFailure = kind;
        end(State.FAILED);
    }

    void succeeded() {
        end(State.DONE);
    }

    /** The setup screen closes: nobody said no, so a download that is cut off here may start again. */
    void dropped() {
        if (mState == State.RUNNING) {
            mState = State.IDLE;
            mPhone.endDownload();
        }
    }

    private void end(State state) {
        if (mState == State.RUNNING) {
            mState = state;
            mPhone.hold();
            mPhone.endDownload();
        }
    }
}
