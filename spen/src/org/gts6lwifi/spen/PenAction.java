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

import android.view.KeyEvent;

import java.util.Locale;

/** What a gesture of the pen's button can do: most press a key, which Android acts on */
enum PenAction {
    NONE(R.string.action_none, KeyEvent.KEYCODE_UNKNOWN),
    PLAY_PAUSE(R.string.action_play_pause, KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE),
    NEXT_TRACK(R.string.action_next_track, KeyEvent.KEYCODE_MEDIA_NEXT),
    PREVIOUS_TRACK(R.string.action_previous_track, KeyEvent.KEYCODE_MEDIA_PREVIOUS),
    VOLUME_UP(R.string.action_volume_up, KeyEvent.KEYCODE_VOLUME_UP),
    VOLUME_DOWN(R.string.action_volume_down, KeyEvent.KEYCODE_VOLUME_DOWN),
    NEXT_PAGE(R.string.action_next_page, KeyEvent.KEYCODE_DPAD_RIGHT),
    PREVIOUS_PAGE(R.string.action_previous_page, KeyEvent.KEYCODE_DPAD_LEFT),
    SCROLL_UP(R.string.action_scroll_up, KeyEvent.KEYCODE_PAGE_UP),
    SCROLL_DOWN(R.string.action_scroll_down, KeyEvent.KEYCODE_PAGE_DOWN),
    BACK(R.string.action_back, KeyEvent.KEYCODE_BACK),
    HOME(R.string.action_home, KeyEvent.KEYCODE_HOME),
    RECENT_APPS(R.string.action_recent_apps, KeyEvent.KEYCODE_RECENT_APPS),
    SCREENSHOT(R.string.action_screenshot, KeyEvent.KEYCODE_SCREENSHOT),
    OPEN_NOTES(R.string.action_open_notes, KeyEvent.KEYCODE_STYLUS_BUTTON_TAIL),
    OPEN_CAMERA(R.string.action_open_camera, KeyEvent.KEYCODE_UNKNOWN),
    /** Of what the user doesn't choose: with the camera open, the button takes a picture */
    TAKE_PICTURE(0, KeyEvent.KEYCODE_CAMERA);

    /** What to call it in Settings, or 0 */
    final int label;
    final int keyCode;

    PenAction(int label, int keyCode) {
        this.label = label;
        this.keyCode = keyCode;
    }

    /** What the setting has for it */
    String value() {
        return name().toLowerCase(Locale.ROOT);
    }

    /** The action a setting says, or null */
    static PenAction fromValue(String value) {
        for (PenAction action : values()) {
            if (action.value().equals(value)) return action;
        }
        return null;
    }
}
