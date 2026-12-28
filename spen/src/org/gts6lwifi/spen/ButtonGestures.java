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

/**
 * Tells the gestures of the pen's button apart: pressed once or twice, held,
 * or held while the pen is moved in the air. Without a clock of its own: the
 * caller says when things happen, and calls {@link #onTimeout} when
 * {@link #timeout} asks for it.
 */
class ButtonGestures {
    enum Gesture { PRESS, DOUBLE_PRESS, HOLD, LEFT, RIGHT, UP, DOWN }

    interface Listener {
        void onGesture(Gesture gesture);
    }

    /** {@link #timeout} if there is nothing to wait for */
    static final long NO_TIMEOUT = -1;

    static final long HOLD_MS = 500;
    static final long DOUBLE_PRESS_MS = 300;
    /** A single report of more than this is a movement that is meant (LineageOS's value) */
    static final int MOTION_THRESHOLD = 100;

    private enum State {
        IDLE,
        /** Pressed, and maybe held yet or moved */
        DOWN,
        /** Released, and maybe pressed again yet */
        RELEASED,
        /** Pressed, and the gesture was told */
        DONE,
    }

    private final Listener mListener;
    private boolean mDoublePress;
    private State mState = State.IDLE;
    private boolean mSecond;
    private long mTimeout = NO_TIMEOUT;

    ButtonGestures(Listener listener) {
        mListener = listener;
    }

    /** Whether to wait for a second press. Without, a single one is told at once. */
    void setDoublePress(boolean enabled) {
        mDoublePress = enabled;
    }

    /** When to call {@link #onTimeout}, in the time that the caller gives */
    long timeout() {
        return mTimeout;
    }

    void onButtonDown(long now) {
        mSecond = mState == State.RELEASED;
        mState = State.DOWN;
        mTimeout = now + HOLD_MS;
    }

    void onButtonUp(long now) {
        if (mState == State.DOWN) {
            if (mSecond) {
                finish(State.IDLE, Gesture.DOUBLE_PRESS);
            } else if (mDoublePress) {
                mState = State.RELEASED;
                mTimeout = now + DOUBLE_PRESS_MS;
            } else {
                finish(State.IDLE, Gesture.PRESS);
            }
        } else if (mState == State.DONE) {
            mState = State.IDLE;
        }
    }

    void onMotion(int right, int up) {
        if (mState != State.DOWN) return;
        if (Math.max(Math.abs(right), Math.abs(up)) <= MOTION_THRESHOLD) return;
        if (Math.abs(right) > Math.abs(up)) {
            finish(State.DONE, right > 0 ? Gesture.RIGHT : Gesture.LEFT);
        } else {
            finish(State.DONE, up > 0 ? Gesture.UP : Gesture.DOWN);
        }
    }

    void onTimeout(long now) {
        if (mTimeout == NO_TIMEOUT || now < mTimeout) return;
        if (mState == State.DOWN) {
            finish(State.DONE, Gesture.HOLD);
        } else {
            finish(State.IDLE, Gesture.PRESS);
        }
    }

    /** The button won't be released any more: the pen is gone */
    void reset() {
        mState = State.IDLE;
        mTimeout = NO_TIMEOUT;
    }

    private void finish(State state, Gesture gesture) {
        mState = state;
        mTimeout = NO_TIMEOUT;
        mListener.onGesture(gesture);
    }
}
