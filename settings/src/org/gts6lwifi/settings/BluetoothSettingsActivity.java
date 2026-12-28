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
import androidx.preference.SwitchPreferenceCompat;

import com.android.settingslib.widget.SettingsBasePreferenceFragment;

/** What the Bluetooth stack does with sound, beyond what Settings itself offers */
public class BluetoothSettingsActivity extends PageActivity {
    /** Read by the stack (patches/packages/modules/Bluetooth) as headphones connect */
    static final String SBC_DUAL_CHANNEL_PROPERTY = "persist.bluetooth.a2dp_sbc.dual_channel";
    /** Read by the stack, too */
    static final String DUAL_AUDIO_PROPERTY = "persist.bluetooth.a2dp_dual_audio";
    /** Read by init (init.gts6lwifi.rc), which turns the profiles on at boot */
    static final String SPEAKER_PROPERTY = "persist.sys.gts6lwifi.bluetooth_speaker";

    @Override
    Fragment createPage() {
        return new BluetoothFragment();
    }

    public static class BluetoothFragment extends SettingsBasePreferenceFragment
            implements Preference.OnPreferenceChangeListener {
        private SwitchPreferenceCompat mSbcDualChannel;
        private SwitchPreferenceCompat mDualAudio;
        private SwitchPreferenceCompat mSpeaker;

        @Override
        public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
            setPreferencesFromResource(R.xml.bluetooth_settings, rootKey);
            mSbcDualChannel = findPreference("sbc_dual_channel");
            mSbcDualChannel.setOnPreferenceChangeListener(this);
            mDualAudio = findPreference("dual_audio");
            mDualAudio.setOnPreferenceChangeListener(this);
            mSpeaker = findPreference("bluetooth_speaker");
            mSpeaker.setOnPreferenceChangeListener(this);
        }

        @Override
        public void onResume() {
            super.onResume();
            mSbcDualChannel.setChecked(
                    SystemProperties.getBoolean(SBC_DUAL_CHANNEL_PROPERTY, false));
            mDualAudio.setChecked(SystemProperties.getBoolean(DUAL_AUDIO_PROPERTY, false));
            mSpeaker.setChecked(SystemProperties.getBoolean(SPEAKER_PROPERTY, false));
        }

        @Override
        public boolean onPreferenceChange(Preference preference, Object value) {
            String property;
            if (preference == mSpeaker) {
                property = SPEAKER_PROPERTY;
            } else if (preference == mDualAudio) {
                property = DUAL_AUDIO_PROPERTY;
            } else {
                property = SBC_DUAL_CHANNEL_PROPERTY;
            }
            SystemProperties.set(property, (Boolean) value ? "1" : "0");
            return true;
        }
    }
}
