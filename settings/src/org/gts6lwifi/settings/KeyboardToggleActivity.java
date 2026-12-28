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

import android.app.Activity;
import android.content.ContentResolver;
import android.os.Bundle;
import android.provider.Settings;

/**
 * Shows the on-screen keyboard along with the keyboard cover's, or stops to:
 * "Show on-screen keyboard" in Settings, Physical keyboard. Without anything
 * to see.
 */
public class KeyboardToggleActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final ContentResolver resolver = getContentResolver();
        final boolean shown = Settings.Secure.getInt(resolver,
                Settings.Secure.SHOW_IME_WITH_HARD_KEYBOARD, 0) != 0;
        Settings.Secure.putInt(resolver, Settings.Secure.SHOW_IME_WITH_HARD_KEYBOARD,
                shown ? 0 : 1);
        finish();
    }
}
