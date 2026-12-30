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

package vendor.gts6lwifi.spen;

/**
 * The S Pen's side of the tablet: whether it charges the pen on its back and
 * watches for it with the screen off, and the way for what the pen says over
 * Bluetooth to reach the S Pen's sensors.
 */
@VintfStability
interface ISPen {
    /**
     * Whether the tablet charges the pen: not if the pen isn't on its back.
     *
     * @throws EX_SERVICE_SPECIFIC with an errno if the digitizer doesn't say
     */
    boolean isCharging();

    /**
     * Whether the pen may be charged. It is by default. Allowed again, a pen on
     * the tablet's back can be found over Bluetooth for about a minute, but its
     * charge is interrupted meanwhile. Allowed once more, it no longer is: call
     * that when the pen was found.
     *
     * @throws EX_SERVICE_SPECIFIC with an errno if the digitizer can't be set
     */
    void setChargingAllowed(in boolean allowed);

    /**
     * Whether the pen may wake the tablet, with its button held over the dark
     * screen. It may by default.
     *
     * @throws EX_SERVICE_SPECIFIC with an errno if the digitizer can't be set
     */
    void setWakeupAllowed(in boolean allowed);

    /**
     * Whether the digitizer senses the pen on or over the screen, where the
     * pen's button is input for the app there.
     */
    boolean isNearScreen();

    /** The pen connected over Bluetooth, or its connection was lost. */
    oneway void onConnectionChanged(in boolean connected);

    /** The pen's battery level, in percent. */
    oneway void onBatteryLevelChanged(in int level);

    /** The pen's button was pressed or released. */
    oneway void onButtonChanged(in boolean pressed);

    /**
     * The pen moved with its button held: to the right and up, as the pen
     * counts it.
     */
    oneway void onMotion(in int right, in int up);
}
