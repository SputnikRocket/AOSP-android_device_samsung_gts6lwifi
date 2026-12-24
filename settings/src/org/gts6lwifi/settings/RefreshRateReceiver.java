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
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.provider.Settings;

/**
 * Has Android keep to the panel's one refresh rate, unless the user chose otherwise.
 *
 * <p>The panel refreshes at 60.39 Hz. Battery Saver limits what is drawn to 60 frames per second,
 * and an app's window can ask for that, too. SurfaceFlinger then draws for every other refresh, at
 * 30, unless Android doesn't match the frame rate to the content at all.
 */
public class RefreshRateReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        if (!Intent.ACTION_LOCKED_BOOT_COMPLETED.equals(intent.getAction())) return;
        ContentResolver resolver = context.getContentResolver();
        if (Settings.Secure.getString(resolver, Settings.Secure.MATCH_CONTENT_FRAME_RATE) == null) {
            Settings.Secure.putInt(
                    resolver,
                    Settings.Secure.MATCH_CONTENT_FRAME_RATE,
                    Settings.Secure.MATCH_CONTENT_FRAMERATE_NEVER);
        }
    }
}
