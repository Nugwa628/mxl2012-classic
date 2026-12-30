// SPDX-License-Identifier: AGPL-3.0-or-later
package com.d2pocket.app;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** A small strict JSON reader without Android classes: objects are Maps, arrays Lists, whole numbers Longs. */
final class Json {
    private static final int MAX_DEPTH = 32;
    private static final Pattern NUMBER = Pattern.compile("-?(0|[1-9]\\d*)(\\.\\d+)?([eE][+-]?\\d+)?");

    private final String mText;
    private int mAt;

    private Json(String text) {
        mText = text;
    }

    /** Throws IllegalArgumentException for anything that is not one JSON value. */
    static Object parse(String text) {
        Json json = new Json(text);
        Object value = json.value(0);
        json.space();
        if (json.mAt != text.length()) {
            throw json.wrong();
        }
        return value;
    }

    private Object value(int depth) {
        if (depth > MAX_DEPTH) {
            throw wrong();
        }
        space();
        if (mAt >= mText.length()) {
            throw wrong();
        }
        switch (mText.charAt(mAt)) {
            case '{':
                return object(depth);
            case '[':
                return array(depth);
            case '"':
                return string();
            case 't':
                return word("true", Boolean.TRUE);
            case 'f':
                return word("false", Boolean.FALSE);
            case 'n':
                return word("null", null);
            default:
                return number();
        }
    }

    private Map<String, Object> object(int depth) {
        mAt++;
        Map<String, Object> object = new LinkedHashMap<>();
        if (next('}')) {
            return object;
        }
        do {
            space();
            if (mAt >= mText.length() || mText.charAt(mAt) != '"') {
                throw wrong();
            }
            String key = string();
            if (!next(':') || object.containsKey(key)) {
                throw wrong();
            }
            object.put(key, value(depth + 1));
        } while (next(','));
        if (!next('}')) {
            throw wrong();
        }
        return object;
    }

    private List<Object> array(int depth) {
        mAt++;
        List<Object> array = new ArrayList<>();
        if (next(']')) {
            return array;
        }
        do {
            array.add(value(depth + 1));
        } while (next(','));
        if (!next(']')) {
            throw wrong();
        }
        return array;
    }

    private String string() {
        StringBuilder out = new StringBuilder();
        for (mAt++; mAt < mText.length(); mAt++) {
            char c = mText.charAt(mAt);
            if (c == '"') {
                mAt++;
                return out.toString();
            }
            if (c < 0x20) {
                throw wrong();
            }
            if (c != '\\') {
                out.append(c);
                continue;
            }
            if (++mAt >= mText.length()) {
                break;
            }
            char escaped = mText.charAt(mAt);
            int plain = "\"\\/bfnrt".indexOf(escaped);
            if (plain >= 0) {
                out.append("\"\\/\b\f\n\r\t".charAt(plain));
            } else if (escaped == 'u' && mAt + 4 < mText.length()
                    && mText.substring(mAt + 1, mAt + 5).matches("[0-9a-fA-F]{4}")) {
                out.append((char) Integer.parseInt(mText.substring(mAt + 1, mAt + 5), 16));
                mAt += 4;
            } else {
                throw wrong();
            }
        }
        throw wrong();
    }

    private Object number() {
        Matcher number = NUMBER.matcher(mText).region(mAt, mText.length());
        if (!number.lookingAt()) {
            throw wrong();
        }
        mAt = number.end();
        if (number.group(2) == null && number.group(3) == null) {
            return Long.valueOf(number.group());
        }
        return Double.valueOf(number.group());
    }

    private Object word(String word, Object value) {
        if (!mText.startsWith(word, mAt)) {
            throw wrong();
        }
        mAt += word.length();
        return value;
    }

    private boolean next(char c) {
        space();
        if (mAt < mText.length() && mText.charAt(mAt) == c) {
            mAt++;
            return true;
        }
        return false;
    }

    private void space() {
        while (mAt < mText.length() && " \t\r\n".indexOf(mText.charAt(mAt)) >= 0) {
            mAt++;
        }
    }

    private IllegalArgumentException wrong() {
        return new IllegalArgumentException("bad JSON at " + mAt);
    }
}
