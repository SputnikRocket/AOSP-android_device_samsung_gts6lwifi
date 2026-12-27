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

#define LOG_TAG "CameraHal"

#include "JpegEncoder.h"

#include <android-base/logging.h>
#include <setjmp.h>
#include <stdio.h>

#include <algorithm>
#include <array>
#include <vector>

extern "C" {
#include <jpeglib.h>
}

namespace gts6lwifi {

namespace {

// libjpeg's errors don't return
struct ErrorManager {
    jpeg_error_mgr base;
    jmp_buf failed;
};

[[noreturn]] void onError(j_common_ptr info) {
    char message[JMSG_LENGTH_MAX];
    info->err->format_message(info, message);
    LOG(ERROR) << "libjpeg: " << message;
    longjmp(reinterpret_cast<ErrorManager*>(info->err)->failed, 1);
}

// A destination of a fixed size
struct Destination {
    jpeg_destination_mgr base;
    std::span<uint8_t> buffer;
};

void initDestination(j_compress_ptr info) {
    auto* destination = reinterpret_cast<Destination*>(info->dest);
    destination->base.next_output_byte = destination->buffer.data();
    destination->base.free_in_buffer = destination->buffer.size();
}

boolean emptyDestination(j_compress_ptr info) {
    LOG(ERROR) << "A JPEG doesn't fit its buffer";
    longjmp(reinterpret_cast<ErrorManager*>(info->err)->failed, 1);
}

void termDestination(j_compress_ptr) {}

}  // namespace

size_t encodeJpeg(const Nv12View& picture, int quality, std::span<const uint8_t> exif,
                  std::span<uint8_t> jpeg) {
    // libjpeg takes whole blocks of 16x16 pixels, 8x8 for the chroma planes
    constexpr size_t kLumaRows = 2 * DCTSIZE;
    constexpr size_t kChromaRows = DCTSIZE;
    const auto width = static_cast<size_t>(picture.size.width);
    const auto height = static_cast<size_t>(picture.size.height);
    const size_t paddedWidth = (width + kLumaRows - 1) & ~(kLumaRows - 1);
    const size_t chromaWidth = width / 2;
    const size_t paddedChromaWidth = paddedWidth / 2;

    // Before setjmp(), so that they are destroyed
    std::vector<uint8_t> lumaCopy(paddedWidth != width ? paddedWidth * kLumaRows : 0);
    std::vector<uint8_t> chromaCopy(paddedChromaWidth * kChromaRows * 2);
    std::array<JSAMPROW, kLumaRows> luma;
    std::array<JSAMPROW, kChromaRows> cb;
    std::array<JSAMPROW, kChromaRows> cr;
    for (size_t row = 0; row < kChromaRows; row++) {
        cb[row] = chromaCopy.data() + row * paddedChromaWidth;
        cr[row] = chromaCopy.data() + (kChromaRows + row) * paddedChromaWidth;
    }
    std::array<JSAMPARRAY, 3> planes = {luma.data(), cb.data(), cr.data()};

    jpeg_compress_struct info = {};
    ErrorManager error = {};
    info.err = jpeg_std_error(&error.base);
    error.base.error_exit = onError;
    if (setjmp(error.failed)) {
        jpeg_destroy_compress(&info);
        return 0;
    }
    jpeg_create_compress(&info);

    Destination destination = {};
    destination.base.init_destination = initDestination;
    destination.base.empty_output_buffer = emptyDestination;
    destination.base.term_destination = termDestination;
    destination.buffer = jpeg;
    info.dest = &destination.base;

    info.image_width = static_cast<JDIMENSION>(width);
    info.image_height = static_cast<JDIMENSION>(height);
    info.input_components = 3;
    info.in_color_space = JCS_YCbCr;
    jpeg_set_defaults(&info);
    jpeg_set_quality(&info, quality, TRUE);
    info.raw_data_in = TRUE;
    info.dct_method = JDCT_ISLOW;
    info.comp_info[0].h_samp_factor = 2;
    info.comp_info[0].v_samp_factor = 2;
    for (int component = 1; component < 3; component++) {
        info.comp_info[component].h_samp_factor = 1;
        info.comp_info[component].v_samp_factor = 1;
    }
    // Exif's segment has to be the first
    info.write_JFIF_header = exif.empty() ? TRUE : FALSE;
    jpeg_start_compress(&info, TRUE);
    if (!exif.empty()) {
        jpeg_write_marker(&info, JPEG_APP0 + 1, exif.data(),
                          static_cast<unsigned int>(exif.size()));
    }

    while (info.next_scanline < info.image_height) {
        for (size_t row = 0; row < kLumaRows; row++) {
            const size_t line = std::min<size_t>(info.next_scanline + row, height - 1);
            const uint8_t* source = picture.luma + line * picture.lumaStride;
            if (lumaCopy.empty()) {
                // Only the encoder's own colour conversion would write to it
                luma[row] = const_cast<JSAMPROW>(source);
                continue;
            }
            uint8_t* copy = lumaCopy.data() + row * paddedWidth;
            std::copy_n(source, width, copy);
            std::fill(copy + width, copy + paddedWidth, source[width - 1]);
            luma[row] = copy;
        }
        for (size_t row = 0; row < kChromaRows; row++) {
            const size_t line = std::min<size_t>(info.next_scanline / 2 + row, height / 2 - 1);
            const uint8_t* source = picture.chroma + line * picture.chromaStride;
            for (size_t column = 0; column < chromaWidth; column++) {
                cb[row][column] = source[2 * column];
                cr[row][column] = source[2 * column + 1];
            }
            std::fill(cb[row] + chromaWidth, cb[row] + paddedChromaWidth, cb[row][chromaWidth - 1]);
            std::fill(cr[row] + chromaWidth, cr[row] + paddedChromaWidth, cr[row][chromaWidth - 1]);
        }
        jpeg_write_raw_data(&info, planes.data(), kLumaRows);
    }

    jpeg_finish_compress(&info);
    const size_t size = jpeg.size() - destination.base.free_in_buffer;
    jpeg_destroy_compress(&info);
    return size;
}

}  // namespace gts6lwifi
