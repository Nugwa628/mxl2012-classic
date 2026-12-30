// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import android.graphics.Typeface;
import android.os.Bundle;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/**
 * About, licence and AGPL-3.0 Corresponding Source offer page inside SetupActivity.
 * Reads the bundled legal texts from APK assets (synced from repo LICENSE, NOTICE and android/SOURCE_OFFER.txt).
 */
final class AboutPage {
    private enum View { OVERVIEW, SOURCE_OFFER, LICENSE, NOTICES, THIRD_PARTY }

    private static final String ASSET_SOURCE_OFFER = "SOURCE_OFFER.txt";
    private static final String ASSET_LICENSE = "LICENSE-AGPL-3.0.txt";
    private static final String ASSET_NOTICES = "NOTICE.txt";
    private static final String ASSET_THIRD_PARTY = "THIRD_PARTY_LICENSES.txt";

    private final SetupActivity mScreen;
    private View mView = View.OVERVIEW;
    private String mCachedAsset;
    private String mCachedText;

    AboutPage(SetupActivity screen) {
        mScreen = screen;
    }

    void reset() {
        mView = View.OVERVIEW;
    }

    void save(Bundle outState) {
        outState.putString("aboutView", mView.name());
    }

    void restore(Bundle state) {
        View view = SetupActivity.stored(View.class, state, "aboutView");
        mView = view != null ? view : View.OVERVIEW;
    }

    void goBack() {
        if (mView != View.OVERVIEW) {
            mView = View.OVERVIEW;
            mScreen.showNow();
        } else {
            mScreen.closeAbout();
        }
    }

    void show() {
        switch (mView) {
            case SOURCE_OFFER:
                showDocument(R.string.about_source_offer, ASSET_SOURCE_OFFER);
                break;
            case LICENSE:
                showDocument(R.string.about_license, ASSET_LICENSE);
                break;
            case NOTICES:
                showDocument(R.string.about_notices, ASSET_NOTICES);
                break;
            case THIRD_PARTY:
                showDocument(R.string.about_third_party, ASSET_THIRD_PARTY);
                break;
            default:
                showOverview();
                break;
        }
    }

    private void showOverview() {
        String title = mScreen.getString(R.string.about_title, mScreen.getString(R.string.app_name));
        String update = updateLine();
        if (!mScreen.begin(title, mView.name(), BuildConfig.VERSION_NAME, BuildConfig.APPLICATION_ID, update)) {
            return;
        }
        LinearLayout card = mScreen.card();
        card.addView(mScreen.text(
                mScreen.getString(R.string.about_version, BuildConfig.VERSION_NAME, BuildConfig.VERSION_CODE),
                16, SetupActivity.TEXT));
        if (!update.isEmpty()) {
            card.addView(mScreen.text(update, 14, SetupActivity.TEXT), mScreen.matchWrap(4));
        }
        card.addView(mScreen.text(
                mScreen.getString(R.string.about_app_id, BuildConfig.APPLICATION_ID),
                14, SetupActivity.DIM), mScreen.matchWrap(4));
        String sourceLine = BuildConfig.SOURCE_URL.isEmpty()
                ? mScreen.getString(R.string.about_source_unconfigured)
                : mScreen.getString(R.string.about_source_url, BuildConfig.SOURCE_URL);
        TextView sourceView = mScreen.text(sourceLine, 14, SetupActivity.TEXT);
        sourceView.setTextIsSelectable(true);
        card.addView(sourceView, mScreen.matchWrap(6));
        card.addView(mScreen.text(
                mScreen.getString(R.string.about_license_summary),
                15, SetupActivity.TEXT), mScreen.matchWrap(10));
        mScreen.addToPage(card, 0);

        mScreen.addDim(mScreen.getString(R.string.about_data_note, mScreen.getString(R.string.app_name)));

        mScreen.addButton(R.string.setup_back, false, this::goBack);
        mScreen.addButton(R.string.update_check, false, () -> {
            UpdateNotice.checkNow(mScreen);
            mScreen.showNow();
        });
        mScreen.addButton(R.string.about_third_party, false, () -> open(View.THIRD_PARTY));
        mScreen.addButton(R.string.about_notices, false, () -> open(View.NOTICES));
        mScreen.addButton(R.string.about_license, false, () -> open(View.LICENSE));
        mScreen.addButton(R.string.about_source_offer, true, () -> open(View.SOURCE_OFFER));
        mScreen.end();
    }

    private String updateLine() {
        switch (UpdateNotice.state()) {
            case ASKING:
                return mScreen.getString(R.string.update_checking);
            case FAILED:
                return mScreen.getString(R.string.update_failed);
            case ANSWERED:
                ClassicFeed update = UpdateNotice.update();
                return update == null ? mScreen.getString(R.string.update_none)
                        : mScreen.getString(R.string.update_available, update.android.versionName);
            default:
                return "";
        }
    }

    private void showDocument(int titleId, String assetName) {
        String title = mScreen.getString(titleId);
        if (!mScreen.begin(title, mView.name(), assetName)) {
            return;
        }
        String body = readAsset(assetName);
        TextView view = mScreen.text(body, 13, SetupActivity.TEXT);
        view.setTypeface(Typeface.MONOSPACE);
        view.setTextIsSelectable(true);
        mScreen.addToPage(view, 0);
        mScreen.addButton(R.string.setup_back, true, this::goBack);
        mScreen.end();
    }

    private void open(View view) {
        mView = view;
        mScreen.showNow();
    }

    private String readAsset(String assetName) {
        if (assetName.equals(mCachedAsset) && mCachedText != null) {
            return mCachedText;
        }
        try (InputStream in = mScreen.getAssets().open(assetName)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) >= 0; ) {
                out.write(buf, 0, n);
            }
            mCachedAsset = assetName;
            mCachedText = new String(out.toByteArray(), StandardCharsets.UTF_8);
            return mCachedText;
        } catch (IOException e) {
            return mScreen.getString(R.string.about_unreadable, assetName);
        }
    }
}
