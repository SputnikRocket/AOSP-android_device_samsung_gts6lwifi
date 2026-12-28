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

import android.app.Application;
import android.os.UserHandle;

/** Starts to look after the pen with the system, for all users in one process */
public class SPenApplication extends Application {
    @Override
    public void onCreate() {
        super.onCreate();
        // For other users, there is only the page in Settings
        if (UserHandle.myUserId() == UserHandle.USER_SYSTEM) new PenController(this).start();
    }
}
