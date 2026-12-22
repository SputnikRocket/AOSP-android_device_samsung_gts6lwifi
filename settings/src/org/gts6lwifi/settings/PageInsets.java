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
import android.graphics.Insets;
import android.view.View;
import android.view.WindowInsets;

/**
 * Keeps an activity's page clear of its title bar and the system's bars.
 * Activities are drawn edge to edge, and the title bar then lies on top of
 * the page: the insets the page is given leave room for the system's bars
 * only. Measure where the title bar ends instead, after each layout.
 */
final class PageInsets {
    private PageInsets() {}

    static void apply(Activity activity) {
        View decor = activity.getWindow().getDecorView();
        View page = activity.findViewById(android.R.id.content);

        page.getViewTreeObserver().addOnGlobalLayoutListener(() -> pad(decor, page));
    }

    private static void pad(View decor, View page) {
        View titleBar = decor.findViewById(com.android.internal.R.id.action_bar_container);
        WindowInsets all = decor.getRootWindowInsets();
        Insets bars = all == null ? Insets.NONE
                : all.getInsets(WindowInsets.Type.systemBars()
                        | WindowInsets.Type.displayCutout());
        int[] at = new int[2];
        int top = bars.top;

        if (titleBar != null && titleBar.isShown()) {
            titleBar.getLocationInWindow(at);
            top = Math.max(top, at[1] + titleBar.getHeight());
        }

        // What of the page lies under them, wherever it was laid out
        page.getLocationInWindow(at);
        int left = Math.max(0, bars.left - at[0]);
        int right = Math.max(0, at[0] + page.getWidth() - (decor.getWidth() - bars.right));
        int bottom = Math.max(0, at[1] + page.getHeight() - (decor.getHeight() - bars.bottom));
        top = Math.max(0, top - at[1]);

        if (page.getPaddingLeft() != left || page.getPaddingTop() != top
                || page.getPaddingRight() != right || page.getPaddingBottom() != bottom) {
            page.setPadding(left, top, right, bottom);
        }
    }
}
