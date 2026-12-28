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

import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.os.Bundle;
import android.os.UserManager;

import androidx.preference.ListPreference;
import androidx.preference.Preference;

import com.android.settingslib.collapsingtoolbar.CollapsingToolbarBaseActivity;
import com.android.settingslib.widget.ExpressiveDesignEnabledProvider;
import com.android.settingslib.widget.SettingsBasePreferenceFragment;

import org.gts6lwifi.spen.ButtonGestures.Gesture;

import java.util.Arrays;

/** The S Pen's page in Settings, in the look of Settings' own: Material 3 Expressive */
public class SettingsActivity extends CollapsingToolbarBaseActivity
        implements ExpressiveDesignEnabledProvider {
    /** Whatever the release's flag for it says: the page is made for it */
    @Override
    public boolean isExpressiveDesignEnabled() {
        return true;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (savedInstanceState == null) {
            getSupportFragmentManager()
                    .beginTransaction()
                    .replace(com.android.settingslib.collapsingtoolbar.R.id.content_frame,
                            new PenFragment())
                    .commit();
        }
    }

    public static class PenFragment extends SettingsBasePreferenceFragment
            implements SensorEventListener {
        private SensorManager mSensorManager;
        private PenSettings mSettings;
        private Preference mStatus;
        private boolean mAttached;
        private int mLevel = -1;
        private boolean mCharging;

        @Override
        public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
            mSensorManager = requireContext().getSystemService(SensorManager.class);
            mSettings = new PenSettings(requireContext().getContentResolver());
            getPreferenceManager().setPreferenceDataStore(mSettings);
            setPreferencesFromResource(R.xml.settings, rootKey);

            mStatus = findPreference("status");
            for (Gesture gesture : Gesture.values()) setUpAction(gesture);
            findPreference("forget").setOnPreferenceClickListener(preference -> {
                mSettings.putString(PenSettings.PEN, "");
                return true;
            });

            // They are for every user of the tablet
            getPreferenceScreen().setEnabled(
                    requireContext().getSystemService(UserManager.class).isAdminUser());
        }

        private void setUpAction(Gesture gesture) {
            final PenAction[] actions = Arrays.stream(PenAction.values())
                    .filter(action -> action.label != 0)
                    .toArray(PenAction[]::new);
            final ListPreference preference = findPreference(PenSettings.actionKey(gesture));
            preference.setEntries(Arrays.stream(actions)
                    .map(action -> getString(action.label))
                    .toArray(String[]::new));
            preference.setEntryValues(Arrays.stream(actions)
                    .map(PenAction::value)
                    .toArray(String[]::new));
            preference.setValue(mSettings.getAction(gesture).value());
        }

        @Override
        public void onResume() {
            super.onResume();
            updateStatus();
            for (Sensor sensor : mSensorManager.getSensorList(Sensor.TYPE_ALL)) {
                final String type = sensor.getStringType();
                if (PenController.SENSOR_DETECTOR.equals(type)
                        || PenController.SENSOR_BATTERY.equals(type)) {
                    mSensorManager.registerListener(this, sensor,
                            SensorManager.SENSOR_DELAY_NORMAL);
                }
            }
        }

        @Override
        public void onPause() {
            mSensorManager.unregisterListener(this);
            super.onPause();
        }

        @Override
        public void onSensorChanged(SensorEvent event) {
            if (PenController.SENSOR_BATTERY.equals(event.sensor.getStringType())) {
                mLevel = Math.round(event.values[0]);
                mCharging = event.values[1] != 0;
            } else {
                mAttached = event.values[0] != 0;
            }
            updateStatus();
        }

        @Override
        public void onAccuracyChanged(Sensor sensor, int accuracy) {}

        private void updateStatus() {
            if (mLevel >= 0) {
                mStatus.setTitle(R.string.status_connected);
                mStatus.setSummary(getString(
                        mCharging ? R.string.status_charging : R.string.status_battery, mLevel));
            } else {
                mStatus.setTitle(R.string.status_not_connected);
                mStatus.setSummary(mAttached ? R.string.status_attached : R.string.status_attach);
            }
        }
    }
}
