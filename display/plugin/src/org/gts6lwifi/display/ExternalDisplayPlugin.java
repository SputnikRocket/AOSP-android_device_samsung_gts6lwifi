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
import android.hardware.display.DisplayManager;
import android.os.Handler;
import android.os.SystemProperties;
import android.view.Display;

import com.android.internal.os.BackgroundThread;
import com.android.server.display.plugin.Plugin;

import java.io.PrintWriter;

/**
 * Tells the touchscreen of an external display, as stock's software does: its
 * cable brings noise, which the touchscreen's controller has a mode for. By a
 * property, which init hands to the touchscreen's driver.
 */
public class ExternalDisplayPlugin implements Plugin, DisplayManager.DisplayListener {
    private static final String EXTERNAL_DISPLAY_PROPERTY = "sys.gts6lwifi.external_display";

    private final Context mContext;
    private final Handler mHandler = BackgroundThread.getHandler();

    // Set before the handler first runs update()
    private DisplayManager mDisplayManager;

    private volatile boolean mConnected;

    public ExternalDisplayPlugin(Context context) {
        mContext = context;
    }

    @Override
    public void onBootCompleted() {
        // Not on the system server's own thread, which boot waits for
        mHandler.post(this::start);
    }

    private void start() {
        mDisplayManager = mContext.getSystemService(DisplayManager.class);
        mDisplayManager.registerDisplayListener(this, mHandler,
                DisplayManager.EVENT_TYPE_DISPLAY_ADDED
                        | DisplayManager.EVENT_TYPE_DISPLAY_REMOVED);
        update();
    }

    @Override
    public void onDisplayAdded(int displayId) {
        update();
    }

    @Override
    public void onDisplayRemoved(int displayId) {
        update();
    }

    @Override
    public void onDisplayChanged(int displayId) {}

    private void update() {
        boolean connected = false;
        for (Display display : mDisplayManager.getDisplays()) {
            connected |= display.getType() == Display.TYPE_EXTERNAL;
        }
        if (connected == mConnected) {
            return;
        }
        mConnected = connected;
        SystemProperties.set(EXTERNAL_DISPLAY_PROPERTY, connected ? "1" : "0");
    }

    @Override
    public void dump(PrintWriter pw) {
        pw.println("ExternalDisplayPlugin:");
        pw.println("  mConnected=" + mConnected);
    }
}
