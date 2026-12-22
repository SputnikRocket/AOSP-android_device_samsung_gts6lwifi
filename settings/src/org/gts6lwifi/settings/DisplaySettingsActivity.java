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
import android.os.Bundle;
import android.os.SystemProperties;
import android.preference.Preference;
import android.preference.PreferenceFragment;
import android.preference.SwitchPreference;

/**
 * The sunlight boost: a property that init hands to the panel's driver
 * (its sunlight_boost attribute), which then shows full brightness at its
 * high brightness mode's top.
 */
public class DisplaySettingsActivity extends Activity {
    static final String SUNLIGHT_BOOST_PROPERTY = "persist.sys.gts6lwifi.sunlight_boost";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // Drawn edge to edge: keep the page clear of the system's and the title bar
        findViewById(android.R.id.content).setFitsSystemWindows(true);
        if (savedInstanceState == null) {
            getFragmentManager()
                    .beginTransaction()
                    .replace(android.R.id.content, new DisplayFragment())
                    .commit();
        }
    }

    public static class DisplayFragment extends PreferenceFragment
            implements Preference.OnPreferenceChangeListener {
        @Override
        public void onCreate(Bundle savedInstanceState) {
            super.onCreate(savedInstanceState);
            addPreferencesFromResource(R.xml.display_settings);

            SwitchPreference boost = (SwitchPreference) findPreference("sunlight_boost");
            boost.setChecked(SystemProperties.getBoolean(SUNLIGHT_BOOST_PROPERTY, false));
            boost.setOnPreferenceChangeListener(this);
        }

        @Override
        public boolean onPreferenceChange(Preference preference, Object value) {
            SystemProperties.set(SUNLIGHT_BOOST_PROPERTY, (Boolean) value ? "1" : "0");
            return true;
        }
    }
}
