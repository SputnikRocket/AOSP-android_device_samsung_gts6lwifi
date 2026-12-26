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

package org.gts6lwifi.display;

import android.content.Context;
import android.hardware.display.BrightnessInfo;
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.SystemProperties;
import android.view.Display;

import com.android.internal.os.BackgroundThread;
import com.android.server.display.plugin.Plugin;
import com.android.server.display.plugin.PluginStorage;
import com.android.server.display.plugin.PluginType;
import com.android.server.display.plugin.types.HdrBoostOverride;

import java.io.PrintWriter;

/**
 * Keeps the interface's brightness when HDR content comes on the screen while
 * the sunlight boost shows full brightness (360 nits) at the panel's 500 nits.
 *
 * The panel's driver does the boost, so Android would raise the panel to 500
 * nits for HDR, where it is already, and dim the interface by 360/500 to make
 * up for it. HDR has nothing to gain then: with its boost off, both share the
 * 500 nits.
 */
public class SunlightBoostPlugin implements Plugin, DisplayManager.DisplayListener {
    private static final String SUNLIGHT_BOOST_PROPERTY = "persist.sys.gts6lwifi.sunlight_boost";

    // The backlight levels that the panel's driver boosts (amsa05rb06_shown_level()
    // in the kernel): from full brightness up to where the high brightness mode's
    // own begin
    private static final int BACKLIGHT_MAX = 355;
    private static final int FIRST_BOOSTED_LEVEL = 255;
    private static final int FIRST_HIGH_BRIGHTNESS_LEVEL = 268;

    private final Context mContext;
    private final PluginStorage mStorage;
    private final Handler mHandler = BackgroundThread.getHandler();
    private final Runnable mUpdate = this::update;

    // Set before the handler first runs update()
    private Display mDisplay;

    private volatile boolean mHdrBoostOff;

    public SunlightBoostPlugin(Context context, PluginStorage storage) {
        mContext = context;
        mStorage = storage;
    }

    @Override
    public void onBootCompleted() {
        // Not on the system server's own thread, which boot waits for
        mHandler.post(this::start);
    }

    private void start() {
        DisplayManager displayManager = mContext.getSystemService(DisplayManager.class);
        mDisplay = displayManager.getDisplay(Display.DEFAULT_DISPLAY);
        displayManager.registerDisplayListener(this, mHandler,
                DisplayManager.EVENT_TYPE_DISPLAY_BRIGHTNESS);
        // Runs when the tablet's settings app tells of a change
        SystemProperties.addChangeCallback(this::scheduleUpdate);
        update();
    }

    @Override
    public void onDisplayAdded(int displayId) {}

    @Override
    public void onDisplayRemoved(int displayId) {}

    @Override
    public void onDisplayChanged(int displayId) {
        if (displayId == Display.DEFAULT_DISPLAY) {
            update();
        }
    }

    private void scheduleUpdate() {
        mHandler.removeCallbacks(mUpdate);
        mHandler.post(mUpdate);
    }

    private void update() {
        boolean hdrBoostOff = SystemProperties.getBoolean(SUNLIGHT_BOOST_PROPERTY, false)
                && isAtBoostedBrightness(mDisplay.getBrightnessInfo());
        if (hdrBoostOff == mHdrBoostOff) {
            return;
        }
        mHdrBoostOff = hdrBoostOff;
        mStorage.updateValue(PluginType.HDR_BOOST_OVERRIDE, mDisplay.getUniqueId(),
                hdrBoostOff ? HdrBoostOverride.forHdrOff() : null);
    }

    /**
     * By the brightness that is set, not the adjusted one: that is HDR's while
     * its boost is on, so switching the boost would change it. An app that sets
     * its window's brightness leaves only the adjusted one, so none to go by.
     */
    private static boolean isAtBoostedBrightness(BrightnessInfo info) {
        if (info == null || info.isBrightnessOverrideByWindow) {
            return false;
        }
        // As the composer turns it into a level
        int level = 1 + (int) ((BACKLIGHT_MAX - 1) * info.brightness);
        return level >= FIRST_BOOSTED_LEVEL && level < FIRST_HIGH_BRIGHTNESS_LEVEL;
    }

    @Override
    public void dump(PrintWriter pw) {
        pw.println("SunlightBoostPlugin:");
        pw.println("  mHdrBoostOff=" + mHdrBoostOff);
    }
}
