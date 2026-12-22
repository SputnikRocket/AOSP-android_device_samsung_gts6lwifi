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
import com.android.settingslib.widget.SettingsBasePreferenceFragment;

/**
 * The sunlight boost: a property that init hands to the panel's driver
 * (its sunlight_boost attribute), which then shows full brightness at its
 * high brightness mode's top.
 */
public class DisplaySettingsActivity extends PageActivity {
    static final String SUNLIGHT_BOOST_PROPERTY = "persist.sys.gts6lwifi.sunlight_boost";

    @Override
    Fragment createPage() {
        return new DisplayFragment();
    }

    public static class DisplayFragment extends SettingsBasePreferenceFragment
            implements Preference.OnPreferenceChangeListener {
        private MainSwitchPreference mBoost;

        @Override
        public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
            setPreferencesFromResource(R.xml.display_settings, rootKey);
            mBoost = findPreference("sunlight_boost");
            mBoost.setOnPreferenceChangeListener(this);
        }

        @Override
        public void onResume() {
            super.onResume();
            mBoost.setChecked(SystemProperties.getBoolean(SUNLIGHT_BOOST_PROPERTY, false));
        }

        @Override
        public boolean onPreferenceChange(Preference preference, Object value) {
            SystemProperties.set(SUNLIGHT_BOOST_PROPERTY, (Boolean) value ? "1" : "0");
            return true;
        }
    }
}
