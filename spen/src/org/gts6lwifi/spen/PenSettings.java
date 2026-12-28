/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package org.gts6lwifi.spen;

import android.content.ContentResolver;
import android.net.Uri;
import android.provider.Settings;

import androidx.preference.PreferenceDataStore;

import org.gts6lwifi.spen.ButtonGestures.Gesture;

import java.util.Locale;
import java.util.Map;

/**
 * The user's choices, and the pen that is known. There is one pen, whoever
 * uses the tablet: they are global settings, by the keys of the preferences.
 */
class PenSettings extends PreferenceDataStore {
    private static final String PREFIX = "gts6lwifi_spen_";

    /** Whether to connect to the pen */
    static final String CONNECT = "connect";
    /** Whether the pen may wake the tablet */
    static final String WAKEUP = "wakeup";
    /** Whether to open the notes app when the pen is taken off the back */
    static final String NOTES_ON_REMOVAL = "notes_on_removal";
    /** The pen, as its address's type and the address, or none */
    static final String PEN = "pen";

    private static final Map<Gesture, PenAction> DEFAULT_ACTIONS = Map.of(
            Gesture.PRESS, PenAction.PLAY_PAUSE,
            Gesture.HOLD, PenAction.OPEN_CAMERA,
            Gesture.LEFT, PenAction.PREVIOUS_TRACK,
            Gesture.RIGHT, PenAction.NEXT_TRACK,
            Gesture.UP, PenAction.VOLUME_UP,
            Gesture.DOWN, PenAction.VOLUME_DOWN);

    private final ContentResolver mResolver;

    PenSettings(ContentResolver resolver) {
        mResolver = resolver;
    }

    static Uri uriFor(String key) {
        return Settings.Global.getUriFor(PREFIX + key);
    }

    /** The preference with the action for a gesture */
    static String actionKey(Gesture gesture) {
        return "action_" + gesture.name().toLowerCase(Locale.ROOT);
    }

    PenAction getAction(Gesture gesture) {
        final PenAction action = PenAction.fromValue(getString(actionKey(gesture), null));
        return action != null ? action : DEFAULT_ACTIONS.getOrDefault(gesture, PenAction.NONE);
    }

    boolean isConnectEnabled() {
        return getBoolean(CONNECT, true);
    }

    boolean isWakeupEnabled() {
        return getBoolean(WAKEUP, true);
    }

    boolean opensNotesOnRemoval() {
        return getBoolean(NOTES_ON_REMOVAL, false);
    }

    @Override
    public boolean getBoolean(String key, boolean defValue) {
        return Settings.Global.getInt(mResolver, PREFIX + key, defValue ? 1 : 0) != 0;
    }

    @Override
    public void putBoolean(String key, boolean value) {
        Settings.Global.putInt(mResolver, PREFIX + key, value ? 1 : 0);
    }

    @Override
    public String getString(String key, String defValue) {
        final String value = Settings.Global.getString(mResolver, PREFIX + key);
        return value != null ? value : defValue;
    }

    @Override
    public void putString(String key, String value) {
        Settings.Global.putString(mResolver, PREFIX + key, value);
    }
}
