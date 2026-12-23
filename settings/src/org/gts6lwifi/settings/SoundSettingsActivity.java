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

import android.os.Bundle;
import android.os.SystemProperties;

import androidx.fragment.app.Fragment;
import androidx.preference.Preference;

import com.android.settingslib.widget.MainSwitchPreference;
import com.android.settingslib.widget.SelectorWithWidgetPreference;
import com.android.settingslib.widget.SettingsBasePreferenceFragment;

/** The surround sound, which the audio HAL (audio/SurroundControl.cpp) applies */
public class SoundSettingsActivity extends PageActivity {
    static final String SURROUND_PROPERTY = "persist.sys.gts6lwifi.surround";
    static final String MODE_PROPERTY = "persist.sys.gts6lwifi.surround_mode";
    /** The modes' names for the HAL, the default first: their preferences' keys, too */
    static final String[] MODES = {"auto", "movie", "music", "voice"};

    @Override
    Fragment createPage() {
        return new SoundFragment();
    }

    public static class SoundFragment extends SettingsBasePreferenceFragment
            implements Preference.OnPreferenceChangeListener,
                    SelectorWithWidgetPreference.OnClickListener {
        private MainSwitchPreference mSurround;
        private Preference mModes;

        @Override
        public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
            setPreferencesFromResource(R.xml.sound_settings, rootKey);
            mSurround = findPreference("surround");
            mSurround.setOnPreferenceChangeListener(this);
            mModes = findPreference("surround_modes");
            for (String mode : MODES) {
                SelectorWithWidgetPreference button = findPreference(mode);
                button.setOnClickListener(this);
            }
        }

        @Override
        public void onResume() {
            super.onResume();
            boolean on = SystemProperties.getBoolean(SURROUND_PROPERTY, false);
            mSurround.setChecked(on);
            mModes.setEnabled(on);
            showMode(SystemProperties.get(MODE_PROPERTY, MODES[0]));
        }

        private void showMode(String chosen) {
            for (String mode : MODES) {
                SelectorWithWidgetPreference button = findPreference(mode);
                button.setChecked(mode.equals(chosen));
            }
        }

        @Override
        public boolean onPreferenceChange(Preference preference, Object value) {
            SystemProperties.set(SURROUND_PROPERTY, (Boolean) value ? "1" : "0");
            mModes.setEnabled((Boolean) value);
            return true;
        }

        @Override
        public void onRadioButtonClicked(SelectorWithWidgetPreference button) {
            SystemProperties.set(MODE_PROPERTY, button.getKey());
            showMode(button.getKey());
        }
    }
}
