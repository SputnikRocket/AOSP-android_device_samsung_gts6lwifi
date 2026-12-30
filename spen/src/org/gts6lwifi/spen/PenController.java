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

import android.Manifest;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanFilter;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.database.ContentObserver;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.net.Uri;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.ParcelUuid;
import android.os.PowerManager;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.ServiceSpecificException;
import android.os.SystemClock;
import android.util.Log;

import vendor.gts6lwifi.spen.ISPen;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Looks after the pen: finds it when it is put on the tablet's back, stays
 * connected to it, does what its button is for, and tells the S Pen's sensors
 * and Android's Bluetooth settings what is known of it. All on one thread.
 */
class PenController implements PenConnection.Listener, SensorEventListener {
    private static final String TAG = "SPen";
    private static final String SERVICE = ISPen.DESCRIPTOR + "/default";

    /** The S Pen's sensors (sensors/spen) */
    static final String SENSOR_DETECTOR = "com.samsung.sensor.spen_detector";
    static final String SENSOR_BATTERY = "com.samsung.sensor.spen_battery";

    /**
     * How long the kernel has the pen show itself, by starting its charge over
     * and over, and then some
     */
    private static final long SCAN_MS = 70_000;
    /** A pen on the tablet's back is no further away than this, in dBm */
    private static final int MIN_RSSI = -80;

    /** What to call on the interface: does nothing if that isn't there */
    private interface PenCall {
        void call(ISPen pen) throws RemoteException;
    }

    private final Context mContext;
    private final PenSettings mSettings;
    private final BluetoothAdapter mAdapter;
    private final Handler mHandler;
    private final ButtonGestures mGestures = new ButtonGestures(this::onGesture);
    private final Runnable mButtonTimeout = this::onButtonTimeout;
    private final Runnable mScanTimeout = this::onScanTimeout;

    private PenActionPerformer mPerformer;
    private ISPen mPen;
    private PenConnection mConnection;
    private BluetoothLeScanner mScanner;
    /** The strongest signal of a pen that isn't on the tablet's back, in dBm */
    private int mStrayRssi;
    /** On the tablet's back; null until the sensor has said it */
    private Boolean mAttached;
    /** What the button does now is for the app that is written in */
    private boolean mButtonIsInput;
    private int mBatteryLevel = -1;

    private final ScanCallback mScanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int callbackType, ScanResult result) {
            mHandler.post(() -> onPenFound(result));
        }

        @Override
        public void onScanFailed(int errorCode) {
            Log.e(TAG, "Can't look for the pen: " + errorCode);
        }
    };

    private final BroadcastReceiver mReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (BluetoothAdapter.ACTION_STATE_CHANGED.equals(intent.getAction())) {
                update();
            } else if (isPen(intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE,
                    BluetoothDevice.class))) {
                confirmPairing();
                // Not for Settings to ask about
                abortBroadcast();
            }
        }
    };

    PenController(Context context) {
        mContext = context;
        mSettings = new PenSettings(context.getContentResolver());
        mAdapter = context.getSystemService(BluetoothManager.class).getAdapter();
        final HandlerThread thread = new HandlerThread(TAG);
        thread.start();
        mHandler = new Handler(thread.getLooper());
    }

    void start() {
        mHandler.post(this::startOnThread);
    }

    private void startOnThread() {
        connectService();
        mPerformer = new PenActionPerformer(mContext, mSettings, mHandler);

        final IntentFilter filter = new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED);
        filter.addAction(BluetoothDevice.ACTION_PAIRING_REQUEST);
        filter.setPriority(IntentFilter.SYSTEM_HIGH_PRIORITY);
        mContext.registerReceiver(mReceiver, filter, /* broadcastPermission */ null, mHandler,
                Context.RECEIVER_EXPORTED);

        final ContentObserver observer = new ContentObserver(mHandler) {
            @Override
            public void onChange(boolean selfChange, Uri uri) {
                onSettingChanged(uri);
            }
        };
        for (String key : List.of(PenSettings.CONNECT, PenSettings.WAKEUP, PenSettings.PEN,
                PenSettings.actionKey(ButtonGestures.Gesture.DOUBLE_PRESS))) {
            mContext.getContentResolver()
                    .registerContentObserver(PenSettings.uriFor(key), false, observer);
        }

        final SensorManager sensors = mContext.getSystemService(SensorManager.class);
        for (Sensor sensor : sensors.getSensorList(Sensor.TYPE_ALL)) {
            final String type = sensor.getStringType();
            if (SENSOR_DETECTOR.equals(type) || SENSOR_BATTERY.equals(type)) {
                sensors.registerListener(this, sensor, SensorManager.SENSOR_DELAY_NORMAL, mHandler);
            }
        }

        onSettingChanged(null);
    }

    /** A setting changed, or with null, any of them */
    private void onSettingChanged(Uri uri) {
        mGestures.setDoublePress(mSettings.getAction(ButtonGestures.Gesture.DOUBLE_PRESS)
                != PenAction.NONE);
        if (uri == null || uri.equals(PenSettings.uriFor(PenSettings.WAKEUP))) {
            callPen(pen -> pen.setWakeupAllowed(mSettings.isWakeupEnabled()));
        }
        if (uri == null || uri.equals(PenSettings.uriFor(PenSettings.CONNECT))) {
            // Only its radio needs the battery
            callPen(pen -> pen.setChargingAllowed(mSettings.isConnectEnabled()));
        }
        update();
    }

    // The service

    private void connectService() {
        final IBinder binder = ServiceManager.waitForDeclaredService(SERVICE);
        if (binder == null) {
            Log.e(TAG, "No " + SERVICE);
            return;
        }
        try {
            binder.linkToDeath(() -> mHandler.post(this::onServiceDied), 0);
            mPen = ISPen.Stub.asInterface(binder);
        } catch (RemoteException e) {
            mHandler.post(this::onServiceDied);
        }
    }

    private void onServiceDied() {
        mPen = null;
        connectService();
        if (mBatteryLevel >= 0) callPen(pen -> pen.onBatteryLevelChanged(mBatteryLevel));
    }

    private void callPen(PenCall call) {
        if (mPen == null) return;
        try {
            call.call(mPen);
        } catch (RemoteException | ServiceSpecificException e) {
            Log.e(TAG, "The S Pen's service failed", e);
        }
    }

    // The connection

    /** Connects to the pen, looks for it, or does neither, as things are now */
    private void update() {
        final boolean wanted = mSettings.isConnectEnabled() && mayUseBluetooth()
                && mAdapter.getState() == BluetoothAdapter.STATE_ON;
        final BluetoothDevice pen = wanted ? getKnownPen() : null;

        if (mConnection != null && !mConnection.getDevice().equals(pen)) {
            final BluetoothDevice old = mConnection.getDevice();
            mConnection.close();
            mConnection = null;
            onDisconnected();
            // Forgotten, not only out of use
            if (wanted) old.removeBond();
        }
        if (!wanted || pen != null) stopScan();
        if (pen != null && mConnection == null) {
            mConnection = PenConnection.open(mContext, pen, mHandler::post, this);
        } else if (wanted && pen == null && Boolean.TRUE.equals(mAttached)) {
            startScan();
        }
    }

    /**
     * Android grants a persistent system app its permissions, but only at the first
     * start of a build with another fingerprint
     */
    private boolean mayUseBluetooth() {
        for (String permission : List.of(Manifest.permission.BLUETOOTH_SCAN,
                Manifest.permission.BLUETOOTH_CONNECT)) {
            if (mContext.checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
                Log.w(TAG, "Can't connect to the pen without " + permission);
                return false;
            }
        }
        return true;
    }

    private BluetoothDevice getKnownPen() {
        final String pen = mSettings.getString(PenSettings.PEN, "");
        final int separator = pen.indexOf('/');
        if (separator < 0) return null;
        try {
            return mAdapter.getRemoteLeDevice(pen.substring(separator + 1),
                    Integer.parseInt(pen.substring(0, separator)));
        } catch (IllegalArgumentException e) {
            Log.e(TAG, "The setting has no pen", e);
            return null;
        }
    }

    private void startScan() {
        if (mScanner != null) return;
        final BluetoothLeScanner scanner = mAdapter.getBluetoothLeScanner();
        if (scanner == null) return;

        // Allowed again, the kernel resets the pen's radio, and then starts and
        // stops its charge until told that the pen was found: only a pen that
        // starts to be charged shows itself, also if it is paired with
        // something else
        callPen(pen -> pen.setChargingAllowed(false));
        callPen(pen -> pen.setChargingAllowed(true));

        // Not all pens advertise their service
        final List<ScanFilter> filters = new ArrayList<>();
        filters.add(new ScanFilter.Builder()
                .setManufacturerData(PenConnection.MANUFACTURER, PenConnection.MANUFACTURER_DATA)
                .build());
        PenConnection.SERVICES.forEach(uuid -> filters.add(
                new ScanFilter.Builder().setServiceUuid(new ParcelUuid(uuid)).build()));
        scanner.startScan(filters,
                new ScanSettings.Builder()
                        .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                        .build(),
                mScanCallback);
        mScanner = scanner;
        mStrayRssi = Integer.MIN_VALUE;
        mHandler.postDelayed(mScanTimeout, SCAN_MS);
    }

    private void stopScan() {
        if (mScanner == null) return;
        mHandler.removeCallbacks(mScanTimeout);
        if (mAdapter.getState() == BluetoothAdapter.STATE_ON) mScanner.stopScan(mScanCallback);
        mScanner = null;
    }

    private void onScanTimeout() {
        Log.w(TAG, "The pen on the tablet's back wasn't found, "
                + (mStrayRssi == Integer.MIN_VALUE ? "nor any other"
                        : "only one too far away: " + mStrayRssi + " dBm"));
        stopScan();
    }

    private void onPenFound(ScanResult result) {
        // Not one that is taken off meanwhile, nor somebody else's
        if (mScanner == null || !Boolean.TRUE.equals(mAttached)) return;
        if (result.getRssi() < MIN_RSSI) {
            mStrayRssi = Math.max(mStrayRssi, result.getRssi());
            return;
        }
        Log.i(TAG, "Found the pen, at " + result.getRssi() + " dBm");
        stopScan();
        // Allowed once more, the charge goes on, and with it the pen's radio
        callPen(pen -> pen.setChargingAllowed(true));
        final BluetoothDevice device = result.getDevice();
        // Its observer connects to it
        mSettings.putString(PenSettings.PEN, device.getAddressType() + "/" + device.getAddress());
    }

    private boolean isPen(BluetoothDevice device) {
        return mConnection != null && mConnection.getDevice().equals(device);
    }

    private void confirmPairing() {
        mConnection.getDevice().setPairingConfirmation(true);
    }

    @Override
    public void onConnected() {
        callPen(pen -> pen.onConnectionChanged(true));
    }

    @Override
    public void onDisconnected() {
        mBatteryLevel = -1;
        mGestures.reset();
        mHandler.removeCallbacks(mButtonTimeout);
        callPen(pen -> pen.onConnectionChanged(false));
    }

    @Override
    public void onBatteryLevel(int percent) {
        mBatteryLevel = percent;
        // The sensor then has it for the rest: see onSensorChanged()
        callPen(pen -> pen.onBatteryLevelChanged(percent));
    }

    // The button

    @Override
    public void onButtonMessage(byte[] message) {
        final long now = SystemClock.uptimeMillis();
        for (PenEvent event : PenEvent.parse(message)) {
            switch (event.type()) {
                case BUTTON_DOWN -> {
                    callPen(pen -> pen.onButtonChanged(true));
                    mButtonIsInput = isNearScreen();
                    if (!mButtonIsInput) mGestures.onButtonDown(now);
                }
                case BUTTON_UP -> {
                    callPen(pen -> pen.onButtonChanged(false));
                    if (!mButtonIsInput) mGestures.onButtonUp(now);
                }
                case MOTION -> {
                    callPen(pen -> pen.onMotion(event.right(), event.up()));
                    if (!mButtonIsInput) mGestures.onMotion(event.right(), event.up());
                }
            }
        }
        scheduleButtonTimeout();
    }

    private boolean isNearScreen() {
        final boolean[] near = {false};
        callPen(pen -> near[0] = pen.isNearScreen());
        return near[0];
    }

    private void scheduleButtonTimeout() {
        mHandler.removeCallbacks(mButtonTimeout);
        if (mGestures.timeout() != ButtonGestures.NO_TIMEOUT) {
            mHandler.postAtTime(mButtonTimeout, mGestures.timeout());
        }
    }

    private void onButtonTimeout() {
        mGestures.onTimeout(SystemClock.uptimeMillis());
        scheduleButtonTimeout();
    }

    private void onGesture(ButtonGestures.Gesture gesture) {
        mPerformer.perform(gesture);
    }

    // The sensors

    @Override
    public void onSensorChanged(SensorEvent event) {
        if (SENSOR_BATTERY.equals(event.sensor.getStringType())) {
            onBatteryChanged(Math.round(event.values[0]), event.values[1] != 0);
        } else {
            onAttachedChanged(event.values[0] != 0);
        }
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {}

    private void onAttachedChanged(boolean attached) {
        final boolean removed = Boolean.TRUE.equals(mAttached) && !attached;
        mAttached = attached;
        if (removed && mSettings.opensNotesOnRemoval()
                && mContext.getSystemService(PowerManager.class).isInteractive()) {
            mPerformer.perform(PenAction.OPEN_NOTES);
        }
        if (attached) update();
    }

    /** For the pen's page in Settings, and the battery widgets, once it is paired */
    private void onBatteryChanged(int level, boolean charging) {
        if (level < 0 || mConnection == null) return;
        final BluetoothDevice pen = mConnection.getDevice();
        setMetadata(pen, BluetoothDevice.METADATA_DEVICE_TYPE, BluetoothDevice.DEVICE_TYPE_STYLUS);
        setMetadata(pen, BluetoothDevice.METADATA_MAIN_BATTERY, Integer.toString(level));
        setMetadata(pen, BluetoothDevice.METADATA_MAIN_CHARGING, Boolean.toString(charging));
    }

    private static void setMetadata(BluetoothDevice pen, int key, String value) {
        pen.setMetadata(key, value.getBytes(StandardCharsets.UTF_8));
    }
}
