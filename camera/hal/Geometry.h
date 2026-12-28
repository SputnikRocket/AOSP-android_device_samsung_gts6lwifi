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

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace gts6lwifi {

struct Size {
    int32_t width = 0;
    int32_t height = 0;

    bool operator==(const Size&) const = default;
};

struct Rect {
    float left = 0;
    float top = 0;
    float width = 0;
    float height = 0;
};

struct Point {
    float x = 0;
    float y = 0;
};

// What a picture shows of a frame, if that isn't a rectangle: where the nodes of
// a grid over all of the picture are in the frame, row by row from the top
struct Warp {
    // More rows, because the sensor reads the frame's lines one after the other
    static constexpr int kColumns = 4;
    static constexpr int kRows = 16;

    std::array<Point, (kColumns + 1) * (kRows + 1)> nodes;

    Point& at(int column, int row) { return nodes[row * (kColumns + 1) + column]; }
    const Point& at(int column, int row) const { return nodes[row * (kColumns + 1) + column]; }
};

// The largest part of a rectangle with the size's aspect ratio, in its middle
Rect cropToAspect(const Rect& rect, Size aspect);

// What two rectangles have in common, with a width or height of 0 if nothing
Rect intersect(const Rect& a, const Rect& b);

// The crop region that a request gets: a camera with CENTER_ONLY cropping
// takes the region's size, limited by the zoom, but not its position
Rect centerCropRegion(const Rect& requested, Size activeArray, float maxZoom);

// Where a part of the active array is in a frame. The sensor modes show all of
// the array's width, and the middle of its height.
Rect activeArrayToFrame(const Rect& rect, Size activeArray, Size frame);

// Gives a map of gains (R, Gr, Gb, B for each node, row by row), whose nodes are
// evenly spaced over a frame of a sensor mode, for all of the active array.
// Above and below the frame, it has the gains at its edges.
std::vector<float> frameToActiveArray(std::span<const float> map, Size grid, Size activeArray,
                                      Size frame);

}  // namespace gts6lwifi
