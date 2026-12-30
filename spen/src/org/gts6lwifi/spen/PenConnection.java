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

import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattConnectionSettings;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.BluetoothStatusCodes;
import android.content.Context;
import android.util.Log;

import java.util.ArrayDeque;
import java.util.Queue;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.Executor;

/**
 * The connection to the pen, over Bluetooth Low Energy: the pen has a GATT
 * service of Samsung's, which notifies of its battery level and its button.
 */
class PenConnection extends BluetoothGattCallback {
    private static final String TAG = "SPen";

    /** The services of Samsung's pens, as LineageOS knows them, all with the same contents */
    static final Set<UUID> SERVICES = Set.of(
            UUID.fromString("0000fd6c-0000-1000-8000-00805f9b34fb"),
            UUID.fromString("dc6bb0a8-202e-487c-8f1b-53b37cc837c6"),
            UUID.fromString("edfec62e-9910-0bac-5241-d8bda6932a2f"),
            UUID.fromString("edfec62e-9910-0bac-5241-d8bda6932a30"));

    /** What a pen says of itself in its advertisements: Samsung's company ID, and "SPEN02" */
    static final int MANUFACTURER = 0x0075;
    static final byte[] MANUFACTURER_DATA = {0x01, 'S', 'P', 'E', 'N', '0', '2'};

    private static final UUID BATTERY_LEVEL =
            UUID.fromString("5a87b4ef-3bfa-76a8-e642-92933c31434f");
    private static final UUID BUTTON_EVENT =
            UUID.fromString("6c290d2e-1c03-aca1-ab48-a9b908bae79e");
    private static final UUID CLIENT_CONFIGURATION =
            UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    /** Called on the executor given to {@link #open} */
    interface Listener {
        void onConnected();

        void onDisconnected();

        void onBatteryLevel(int percent);

        void onButtonMessage(byte[] message);
    }

    private final Listener mListener;
    private BluetoothGatt mGatt;
    private boolean mConnected;
    /** Whose notifications are to be turned on yet: GATT does one thing at a time */
    private final Queue<BluetoothGattCharacteristic> mToEnable = new ArrayDeque<>();

    private PenConnection(Listener listener) {
        mListener = listener;
    }

    /**
     * Connects to the pen, whenever it is in reach, and again when it comes
     * back, until {@link #close}. Returns null if Bluetooth is off.
     */
    static PenConnection open(Context context, BluetoothDevice pen, Executor executor,
            Listener listener) {
        final PenConnection connection = new PenConnection(listener);
        connection.mGatt = pen.connectGatt(
                new BluetoothGattConnectionSettings.Builder()
                        .setAutoConnectEnabled(true)
                        .setTransport(BluetoothDevice.TRANSPORT_LE)
                        .build(),
                executor, connection);
        return connection.mGatt != null ? connection : null;
    }

    BluetoothDevice getDevice() {
        return mGatt.getDevice();
    }

    /** Doesn't call the listener any more */
    void close() {
        mGatt.disconnect();
        mGatt.close();
        mGatt = null;
    }

    @Override
    public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
        if (mGatt == null) return;
        final boolean connected = newState == BluetoothProfile.STATE_CONNECTED;
        if (connected == mConnected) return;
        mConnected = connected;
        if (connected) {
            mListener.onConnected();
            gatt.discoverServices();
        } else {
            mListener.onDisconnected();
        }
    }

    @Override
    public void onServiceChanged(BluetoothGatt gatt) {
        if (mGatt != null) gatt.discoverServices();
    }

    @Override
    public void onServicesDiscovered(BluetoothGatt gatt, int status) {
        if (mGatt == null) return;
        mToEnable.clear();
        for (BluetoothGattService service : gatt.getServices()) {
            if (!SERVICES.contains(service.getUuid())) continue;
            for (UUID uuid : new UUID[] {BUTTON_EVENT, BATTERY_LEVEL}) {
                final BluetoothGattCharacteristic it = service.getCharacteristic(uuid);
                if (it != null) mToEnable.add(it);
            }
        }
        if (mToEnable.isEmpty()) Log.e(TAG, "The pen doesn't have its service: " + status);
        enableNext();
    }

    /** Turns on the next notifications, and in the end reads the battery's level once */
    private void enableNext() {
        while (!mToEnable.isEmpty()) {
            final BluetoothGattCharacteristic it = mToEnable.remove();
            final BluetoothGattDescriptor configuration = it.getDescriptor(CLIENT_CONFIGURATION);
            if (configuration != null && mGatt.setCharacteristicNotification(it, true)
                    && mGatt.writeDescriptor(configuration,
                            BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE)
                            == BluetoothStatusCodes.SUCCESS) {
                return;
            }
            Log.w(TAG, "Can't turn on the notifications of " + it.getUuid());
        }
        for (BluetoothGattService service : mGatt.getServices()) {
            final BluetoothGattCharacteristic level = service.getCharacteristic(BATTERY_LEVEL);
            if (level != null) mGatt.readCharacteristic(level);
        }
    }

    @Override
    public void onDescriptorWrite(BluetoothGatt gatt, BluetoothGattDescriptor descriptor,
            int status) {
        if (mGatt == null) return;
        if (status != BluetoothGatt.GATT_SUCCESS) {
            Log.w(TAG, "No notifications of " + descriptor.getCharacteristic().getUuid() + ": "
                    + status);
        }
        enableNext();
    }

    @Override
    public void onCharacteristicRead(BluetoothGatt gatt, BluetoothGattCharacteristic it,
            byte[] value, int status) {
        if (status == BluetoothGatt.GATT_SUCCESS) onCharacteristicChanged(gatt, it, value);
    }

    @Override
    public void onCharacteristicChanged(BluetoothGatt gatt, BluetoothGattCharacteristic it,
            byte[] value) {
        if (mGatt == null || value.length == 0) return;
        if (it.getUuid().equals(BUTTON_EVENT)) {
            mListener.onButtonMessage(value);
        } else if (it.getUuid().equals(BATTERY_LEVEL) && value[0] >= 0 && value[0] <= 100) {
            mListener.onBatteryLevel(value[0]);
        }
    }
}
