// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.Looper;

import java.io.IOException;

/** Whether the channel feed has a newer app. Asked in the setup's process alone; all calls are the UI thread's. */
final class UpdateNotice {
    enum State { NOT_ASKED, ASKING, ANSWERED, FAILED }

    private static State sState = State.NOT_ASKED;
    private static ClassicFeed sFeed;
    private static Runnable sListener;

    private UpdateNotice() {
    }

    /** Run when an answer comes; null for nobody. */
    static void listen(Runnable listener) {
        sListener = listener;
    }

    static State state() {
        return sState;
    }

    /** Once in the process by itself; again after a failure. */
    static void checkOnce() {
        if (sState == State.NOT_ASKED || sState == State.FAILED) {
            check();
        }
    }

    /** The player asked: a dismissed update shows again. */
    static void checkNow(Context context) {
        prefs(context).edit().remove("dismissed").apply();
        if (sState != State.ASKING) {
            check();
        }
    }

    private static void check() {
        sState = State.ASKING;
        Handler handler = new Handler(Looper.getMainLooper());
        Thread thread = new Thread(() -> {
            ClassicFeed feed = null;
            try {
                feed = ClassicFeed.fetch(ClassicFeed.SITE_ROOTS);
            } catch (IOException e) {
                // Offline is no news.
            }
            ClassicFeed answer = feed;
            handler.post(() -> {
                sState = answer != null ? State.ANSWERED : State.FAILED;
                sFeed = answer;
                if (sListener != null) {
                    sListener.run();
                }
            });
        }, "update");
        thread.setDaemon(true);
        thread.start();
    }

    /** The last fetched channel feed; null when none has been fetched yet. */
    static ClassicFeed feed() {
        return sFeed;
    }

    /** The feed with a newer app; null when there is none. */
    static ClassicFeed update() {
        return ClassicFeed.isUpdateAvailable(sFeed, BuildConfig.VERSION_CODE) ? sFeed : null;
    }

    /** As update(), but null for one the player has dismissed. */
    static ClassicFeed banner(Context context) {
        ClassicFeed feed = update();
        return feed != null && prefs(context).getInt("dismissed", 0) != feed.android.versionCode ? feed : null;
    }

    static void dismiss(Context context, int versionCode) {
        prefs(context).edit().putInt("dismissed", versionCode).apply();
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences("update", Context.MODE_PRIVATE);
    }
}
