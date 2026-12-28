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

import android.app.KeyguardManager;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.hardware.camera2.CameraManager;
import android.hardware.input.InputManager;
import android.os.Handler;
import android.os.SystemClock;
import android.os.UserHandle;
import android.provider.MediaStore;
import android.util.ArraySet;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;

import org.gts6lwifi.spen.ButtonGestures.Gesture;

import java.util.Set;

/** Does what the user chose for the gestures of the pen's button */
class PenActionPerformer {
    private static final String TAG = "SPen";

    private final Context mContext;
    private final PenSettings mSettings;
    private final InputManager mInputManager;
    private final Set<String> mOpenCameras = new ArraySet<>();

    private final CameraManager.AvailabilityCallback mCameraCallback =
            new CameraManager.AvailabilityCallback() {
                @Override
                public void onCameraOpened(String cameraId, String packageId) {
                    mOpenCameras.add(cameraId);
                }

                @Override
                public void onCameraClosed(String cameraId) {
                    mOpenCameras.remove(cameraId);
                }
            };

    PenActionPerformer(Context context, PenSettings settings, Handler handler) {
        mContext = context;
        mSettings = settings;
        mInputManager = context.getSystemService(InputManager.class);
        context.getSystemService(CameraManager.class)
                .registerAvailabilityCallback(mCameraCallback, handler);
    }

    void perform(Gesture gesture) {
        PenAction action = mSettings.getAction(gesture);
        if (gesture == Gesture.PRESS && !mOpenCameras.isEmpty()) action = PenAction.TAKE_PICTURE;
        perform(action);
    }

    void perform(PenAction action) {
        if (action == PenAction.OPEN_CAMERA) {
            openCamera();
        } else if (action.keyCode != KeyEvent.KEYCODE_UNKNOWN) {
            pressKey(action.keyCode);
        }
    }

    private void openCamera() {
        // The one for the lock screen can take pictures, but not show older ones
        final Intent intent = new Intent(MediaStore.INTENT_ACTION_STILL_IMAGE_CAMERA_SECURE)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (!mContext.getSystemService(KeyguardManager.class).isKeyguardLocked()) {
            intent.setAction(MediaStore.INTENT_ACTION_STILL_IMAGE_CAMERA);
        }
        try {
            mContext.startActivityAsUser(intent, UserHandle.CURRENT);
        } catch (ActivityNotFoundException e) {
            Log.w(TAG, "No camera app", e);
        }
    }

    private void pressKey(int keyCode) {
        final long now = SystemClock.uptimeMillis();
        injectKey(now, KeyEvent.ACTION_DOWN, keyCode);
        injectKey(now, KeyEvent.ACTION_UP, keyCode);
    }

    private void injectKey(long time, int action, int keyCode) {
        final KeyEvent event = new KeyEvent(time, time, action, keyCode, /* repeat */ 0,
                /* metaState */ 0, KeyCharacterMap.VIRTUAL_KEYBOARD, /* scancode */ 0,
                KeyEvent.FLAG_FROM_SYSTEM, InputDevice.SOURCE_KEYBOARD);
        if (!mInputManager.injectInputEvent(event, InputManager.INJECT_INPUT_EVENT_MODE_ASYNC)) {
            Log.w(TAG, "Can't press " + KeyEvent.keyCodeToString(keyCode));
        }
    }
}
