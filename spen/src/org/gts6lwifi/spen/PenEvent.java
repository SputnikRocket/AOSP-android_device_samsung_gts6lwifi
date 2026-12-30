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

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.List;

/** What the pen reports about its button, in the notifications of a GATT characteristic */
record PenEvent(Type type, int right, int up) {
    enum Type {
        BUTTON_DOWN,
        BUTTON_UP,
        /** How far the pen moved since the last one, with its button held */
        MOTION,
    }

    // A message starts with what it is. A batch has others from its third byte
    // on, each as it would come alone, with a counter where it has values.
    private static final int MESSAGE_UP = 0x00;
    private static final int MESSAGE_DOWN = 0x03;
    private static final int MESSAGE_MOTION = 0x0f;
    private static final int MESSAGE_MOTION_2 = 0x8f;
    /** The same with the button released, which isn't asked for */
    private static final int MESSAGE_MOTION_RELEASED = 0x0e;
    private static final int MESSAGE_MOTION_RELEASED_2 = 0x8e;
    private static final int MESSAGE_BATCH = 0xf0;
    private static final int BATCH_HEADER_SIZE = 2;
    /** The motion's type and two 16-bit distances, to the right and down */
    private static final int MOTION_SIZE = 5;
    /** In a batch, with the counter */
    private static final int BATCH_VALUES_SIZE = 6;

    /** Whatever isn't known, or is cut short, is left out */
    static List<PenEvent> parse(byte[] message) {
        final List<PenEvent> events = new ArrayList<>();
        if (message.length == 0) return events;
        if ((message[0] & 0xff) != MESSAGE_BATCH) {
            add(events, message, 0);
            return events;
        }
        int size;
        for (int i = BATCH_HEADER_SIZE; i < message.length; i += size) {
            size = add(events, message, i);
            if (size == 0) break;
        }
        return events;
    }

    /** Returns the event's size in a batch, 0 if it isn't known */
    private static int add(List<PenEvent> events, byte[] message, int offset) {
        switch (message[offset] & 0xff) {
            case MESSAGE_DOWN -> {
                events.add(new PenEvent(Type.BUTTON_DOWN, 0, 0));
                return 1;
            }
            case MESSAGE_UP -> events.add(new PenEvent(Type.BUTTON_UP, 0, 0));
            case MESSAGE_MOTION, MESSAGE_MOTION_2 -> addMotion(events, message, offset);
            case MESSAGE_MOTION_RELEASED, MESSAGE_MOTION_RELEASED_2 -> { }
            default -> {
                return 0;
            }
        }
        return BATCH_VALUES_SIZE;
    }

    private static void addMotion(List<PenEvent> events, byte[] message, int offset) {
        if (message.length - offset < MOTION_SIZE) return;
        final ByteBuffer buffer = ByteBuffer.wrap(message).order(ByteOrder.LITTLE_ENDIAN);
        events.add(new PenEvent(Type.MOTION, buffer.getShort(offset + 1),
                -buffer.getShort(offset + 3)));
    }
}
