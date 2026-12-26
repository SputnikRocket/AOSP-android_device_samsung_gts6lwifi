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

import android.hardware.health.BatteryChargingPolicy;
import android.hardware.health.IHealth;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.ServiceSpecificException;
import android.util.Log;

import androidx.fragment.app.Fragment;
import androidx.preference.Preference;

import com.android.settingslib.widget.MainSwitchPreference;
import com.android.settingslib.widget.SettingsBasePreferenceFragment;

/**
 * The charge limit: Android's long life charging policy, which the health
 * HAL keeps, and implements as stock's battery protection (85%, again
 * below 80%).
 */
public class BatterySettingsActivity extends PageActivity {
    private static final String TAG = "Gts6lwifiSettings";
    private static final String HEALTH_SERVICE = IHealth.DESCRIPTOR + "/default";

    @Override
    Fragment createPage() {
        return new BatteryFragment();
    }

    /** The health HAL, or null if it isn't there */
    static IHealth getHealth() {
        IBinder binder = ServiceManager.waitForDeclaredService(HEALTH_SERVICE);
        return binder != null ? IHealth.Stub.asInterface(binder) : null;
    }

    public static class BatteryFragment extends SettingsBasePreferenceFragment
            implements Preference.OnPreferenceChangeListener {
        private MainSwitchPreference mLimit;
        private IHealth mHealth;

        @Override
        public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
            setPreferencesFromResource(R.xml.battery_settings, rootKey);
            mLimit = findPreference("charge_limit");
            mLimit.setOnPreferenceChangeListener(this);
        }

        @Override
        public void onResume() {
            super.onResume();
            mHealth = getHealth();
            try {
                if (mHealth == null) throw new UnsupportedOperationException();
                mLimit.setChecked(mHealth.getChargingPolicy() == BatteryChargingPolicy.LONG_LIFE);
                mLimit.setEnabled(true);
                mLimit.setSummary(null);
            } catch (RemoteException | ServiceSpecificException
                    | UnsupportedOperationException e) {
                Log.w(TAG, "No charging policy", e);
                mLimit.setEnabled(false);
                mLimit.setSummary(R.string.charge_limit_unavailable);
            }
        }

        @Override
        public boolean onPreferenceChange(Preference preference, Object value) {
            try {
                mHealth.setChargingPolicy((Boolean) value
                        ? BatteryChargingPolicy.LONG_LIFE
                        : BatteryChargingPolicy.DEFAULT);
                return true;
            } catch (RemoteException | ServiceSpecificException e) {
                Log.e(TAG, "Can't set the charging policy", e);
                return false;
            }
        }
    }
}
