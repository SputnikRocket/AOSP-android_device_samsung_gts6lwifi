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

package com.android.server.display.plugin;

import android.content.Context;

import org.gts6lwifi.display.ExternalDisplayPlugin;
import org.gts6lwifi.display.SunlightBoostPlugin;

import java.util.ArrayList;
import java.util.List;
import java.util.Set;

/** The tablet's display plugins. PluginManager looks for a class of this name. */
public class PluginsProviderImpl implements PluginsProvider {
    @Override
    public List<Plugin> getPlugins(Context context, PluginStorage storage,
            PluginManager.PluginProviderDependencies dependencies,
            Set<PluginType<?>> enabledTypes) {
        List<Plugin> plugins = new ArrayList<>();
        plugins.add(new ExternalDisplayPlugin(context));
        if (enabledTypes.contains(PluginType.HDR_BOOST_OVERRIDE)) {
            plugins.add(new SunlightBoostPlugin(context, storage));
        }
        return plugins;
    }
}
