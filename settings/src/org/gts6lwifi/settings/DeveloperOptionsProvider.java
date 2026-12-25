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

import android.os.SystemProperties;
import android.util.Log;

import com.android.settingslib.drawer.EntriesProvider;
import com.android.settingslib.drawer.EntryController;
import com.android.settingslib.drawer.ProviderSwitch;

import java.util.List;

/** The tablet's switches in Settings, Developer options. */
public class DeveloperOptionsProvider extends EntriesProvider {
    @Override
    protected List<EntryController> createEntryControllers() {
        return List.of(new DesktopModeController());
    }

    /**
     * Desktop mode for the tablet's own display, which Android otherwise only turns on with a
     * keyboard and a touchpad, or with a display that extends this one. System UI reads the
     * property, which AOSP has for tests, as it starts.
     */
    private class DesktopModeController extends EntryController implements ProviderSwitch {
        private static final String TAG = "DesktopModeController";
        private static final String KEY = "gts6lwifi_desktop_mode";
        private static final String CATEGORY = "com.android.settings.category.ia.development";
        private static final String GROUP = "window_management_category";
        private static final String PROPERTY =
                "persist.wm.debug.force_desktop_first_on_default_display_for_testing";

        @Override
        public String getKey() {
            return KEY;
        }

        @Override
        protected MetaData getMetaData() {
            return new MetaData(CATEGORY)
                    .setGroupKey(GROUP)
                    .setTitle(R.string.desktop_mode_title)
                    .setSummary(R.string.desktop_mode_summary);
        }

        @Override
        public boolean isSwitchChecked() {
            return SystemProperties.getBoolean(PROPERTY, false);
        }

        @Override
        public boolean onSwitchCheckedChanged(boolean checked) {
            try {
                SystemProperties.set(PROPERTY, Boolean.toString(checked));
                return true;
            } catch (RuntimeException e) {
                // SELinux lets no app set it on user builds
                Log.e(TAG, "Can't set " + PROPERTY, e);
                return false;
            }
        }

        @Override
        public String getSwitchErrorMessage(boolean attemptedChecked) {
            return getContext().getString(R.string.desktop_mode_unavailable);
        }
    }
}
