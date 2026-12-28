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

package org.gts6lwifi.settings;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.hardware.input.AppLaunchData;
import android.hardware.input.InputGestureData;
import android.hardware.input.InputManager;
import android.hardware.input.KeyGestureEvent;
import android.util.Log;
import android.view.KeyEvent;

/**
 * Gives the keyboard cover's on-screen keyboard key its use, for each user as
 * they start: Android has no key for it, but lets a key open an activity. The
 * cover's key layout (input/) makes it F14.
 */
public class KeyboardReceiver extends BroadcastReceiver {
    private static final String TAG = "Gts6lwifiSettings";

    @Override
    public void onReceive(Context context, Intent intent) {
        if (!Intent.ACTION_LOCKED_BOOT_COMPLETED.equals(intent.getAction())) return;
        final InputGestureData gesture = new InputGestureData.Builder()
                .setTrigger(InputGestureData.createKeyTrigger(KeyEvent.KEYCODE_F14, 0))
                .setKeyGestureType(KeyGestureEvent.KEY_GESTURE_TYPE_LAUNCH_APPLICATION)
                .setAppLaunchData(AppLaunchData.createLaunchDataForComponent(
                        context.getPackageName(), KeyboardToggleActivity.class.getName()))
                .build();
        final int result =
                context.getSystemService(InputManager.class).addCustomInputGesture(gesture);
        // Android keeps it over a restart
        if (result != InputManager.CUSTOM_INPUT_GESTURE_RESULT_SUCCESS
                && result != InputManager.CUSTOM_INPUT_GESTURE_RESULT_ERROR_ALREADY_EXISTS) {
            Log.w(TAG, "No use for the on-screen keyboard key: " + result);
        }
    }
}
