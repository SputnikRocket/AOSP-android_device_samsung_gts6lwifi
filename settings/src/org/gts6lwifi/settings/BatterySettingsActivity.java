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
import android.hardware.health.BatteryChargingPolicy;
import android.hardware.health.IHealth;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.ServiceSpecificException;
import android.preference.Preference;
import android.preference.PreferenceFragment;
import android.preference.SwitchPreference;
import android.util.Log;

/**
 * The charge limit: Android's long life charging policy, which the health
 * HAL keeps, and implements as stock's battery protection (85%, again
 * below 80%).
 */
public class BatterySettingsActivity extends Activity {
    private static final String TAG = "Gts6lwifiSettings";
    private static final String HEALTH_SERVICE = IHealth.DESCRIPTOR + "/default";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // Drawn edge to edge: keep the page clear of the system's and the title bar
        findViewById(android.R.id.content).setFitsSystemWindows(true);
        if (savedInstanceState == null) {
            getFragmentManager()
                    .beginTransaction()
                    .replace(android.R.id.content, new BatteryFragment())
                    .commit();
        }
    }

    /** The health HAL, or null if it isn't there */
    static IHealth getHealth() {
        IBinder binder = ServiceManager.waitForDeclaredService(HEALTH_SERVICE);
        return binder != null ? IHealth.Stub.asInterface(binder) : null;
    }

    public static class BatteryFragment extends PreferenceFragment
            implements Preference.OnPreferenceChangeListener {
        private IHealth mHealth;

        @Override
        public void onCreate(Bundle savedInstanceState) {
            super.onCreate(savedInstanceState);
            addPreferencesFromResource(R.xml.battery_settings);

            SwitchPreference limit = (SwitchPreference) findPreference("charge_limit");
            mHealth = getHealth();
            try {
                if (mHealth == null) throw new UnsupportedOperationException();
                limit.setChecked(mHealth.getChargingPolicy() == BatteryChargingPolicy.LONG_LIFE);
                limit.setOnPreferenceChangeListener(this);
            } catch (RemoteException | ServiceSpecificException
                    | UnsupportedOperationException e) {
                Log.w(TAG, "No charging policy", e);
                limit.setEnabled(false);
                limit.setSummary(R.string.charge_limit_unavailable);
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
