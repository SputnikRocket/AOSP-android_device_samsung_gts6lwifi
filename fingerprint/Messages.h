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

#include <cstddef>
#include <cstdint>

// The fingerprint application's messages, as they are in memory. See
// bringup-notes/trusted-app-protocols.md. Numbers are little-endian, unless a
// comment says otherwise.
namespace gts6lwifi::dualfp {

enum class Command : uint32_t {
    kPrepare = 0x1,
    kEnrollStart = 0x2,
    kEnrollCapture = 0x3,
    kEnrollFinish = 0x4,
    kIdentifyStart = 0x5,
    kIdentifyCapture = 0x6,
    kIdentifyFinish = 0x7,
    kCancel = 0xa,
    kControl = 0xc,
    kToken = 0xd,
    kSetTokenKey = 0xf,
};

enum class Control : uint32_t {
    kBeginEnroll = 0x2b,         // answers with the challenge
    kEndEnroll = 0x2c,
    kMakeSecureId = 0x2d,        // of the user, for the token it checked last
    kGetAuthenticatorId = 0x2e,  // of a secure ID
    kRestoreTokenKey = 0x31,     // as kSetTokenKey answered with it
    kBatteryTemperature = 0x50,  // in tenths of a degree
    kLoadBackground = 0x51,
    kFingerIsLit = 0x57,
    kModel = 0x58,
};

// What to do before the command is sent again
enum class Step : uint32_t {
    kNone = 0,  // go on to the next command
    kStart = 1,
    kStartWithoutCalibration = 2,
    kWaitForLift = 3,
    kWaitForFinger = 4,
    kCaptureStarts = 5,
    kCaptureDone = 6,
    kSleep = 7,
    kReset = 8,
    kPowerCycle = 9,
    kContinue = 0x28,
    kPowerCycleAgain = 0x3e,
};

// Results
constexpr uint32_t kOk = 0;
constexpr uint32_t kBadCalibration = 0x1c;  // it isn't this application's
constexpr uint32_t kNoMatch = 0x20;
constexpr uint32_t kBadImage = 0x27;
constexpr uint32_t kNotEnrolled = 0x29;
constexpr uint32_t kTimeout = 0x30;

constexpr uint32_t kWaitForever = 0xffffffff;

// What was wrong with an image
constexpr uint32_t kImageTooFast = 0x2;
constexpr uint32_t kImageTooSlow = 0x100;
constexpr uint32_t kImageDirty = 0x2000;
constexpr uint32_t kImagePartial = 0x8000000;

constexpr uint32_t kCancelIdentify = 0x19;
constexpr uint32_t kCancelEnroll = 0x1a;

constexpr size_t kMaxCalibration = 0x80000;
constexpr size_t kMaxControlData = 0xfa000;
constexpr size_t kMaxSecureId = 0x400;
constexpr size_t kMaxTokenKey = 0x400;
constexpr size_t kTemplatePiece = 0x8c000;
constexpr size_t kMaxTemplatePieces = 4;
constexpr size_t kUserNameSize = 0x100;
constexpr size_t kPathSize = 101;
constexpr size_t kTokenSize = 69;  // hw_auth_token_t

// Templates and calibrations start with their length, big-endian, without
// what the application adds to encrypt them
constexpr size_t kEncryptionOverhead = 0x74;

// Of the application's buffer, which every command with its response fits in
constexpr size_t kBufferSize = 0x1f41c0;

// Messages are padded to 64 bytes
#define GTS6LWIFI_MESSAGE alignas(64) __attribute__((packed))

struct GTS6LWIFI_MESSAGE PrepareCommand {
    Command command;
    uint8_t unused[4];
    Step step;
    uint8_t calibration[kMaxCalibration];
    uint32_t calibrationSize;
};
static_assert(sizeof(PrepareCommand) == 0x80040);

struct GTS6LWIFI_MESSAGE PrepareResponse {
    Step next;
    uint32_t result;
    uint32_t waitMs;
    uint8_t calibration[kMaxCalibration];
    uint32_t calibrationSize;
};
static_assert(sizeof(PrepareResponse) == 0x80040);

struct GTS6LWIFI_MESSAGE EnrollStartCommand {
    Command command;
    uint8_t unused[4];
    Step step;
    char user[kUserNameSize];
    uint32_t finger;
    uint32_t mode;
    char path[kPathSize];
};
static_assert(sizeof(EnrollStartCommand) == 0x180);

// The commands that have nothing but their step
struct GTS6LWIFI_MESSAGE StepCommand {
    Command command;
    uint8_t unused[4];
    Step step;
};
static_assert(sizeof(StepCommand) == 0x40);

struct GTS6LWIFI_MESSAGE StepResponse {
    Step next;
    uint32_t result;
    uint32_t waitMs;
};
static_assert(sizeof(StepResponse) == 0x40);

struct GTS6LWIFI_MESSAGE EnrollCaptureResponse {
    Step next;
    uint32_t result;
    uint32_t waitMs;
    uint32_t image;
    uint32_t progress;  // in percent
    uint8_t unknown[8];
    uint8_t fingerTemplate[kTemplatePiece];
    uint32_t templateSize;
    uint8_t unused[0xfa040 - 0x8c020];
};
static_assert(sizeof(EnrollCaptureResponse) == 0xfa040);

struct GTS6LWIFI_MESSAGE FinishResponse {
    Step next;
    uint32_t result;
    uint8_t unknown[8];
    uint32_t waitMs;
    uint8_t data[0x6e000];
    uint32_t dataSize;
};
static_assert(sizeof(FinishResponse) == 0x6e040);

struct GTS6LWIFI_MESSAGE IdentifyStartCommand {
    Command command;
    uint32_t piece;  // of the templates, from 0
    Step step;
    char user[kUserNameSize];
    uint8_t templates[kTemplatePiece];
    uint32_t templatesSize;
    uint8_t secureId[kMaxSecureId];
    uint32_t secureIdSize;
    uint8_t token[kTokenSize];
    char path[kPathSize];
};
static_assert(sizeof(IdentifyStartCommand) == 0x8c5c0);

struct GTS6LWIFI_MESSAGE IdentifyStartResponse {
    Step next;
    uint32_t result;
    uint32_t waitMs;
    char fingers[400];
    uint32_t fingersSize;
};
static_assert(sizeof(IdentifyStartResponse) == 0x1c0);

struct GTS6LWIFI_MESSAGE IdentifyCaptureResponse {
    Step next;
    uint32_t result;
    uint32_t waitMs;
    uint32_t image;
    uint32_t mismatch;  // why it is no match
    uint32_t finger;    // that matches, or 0
    uint8_t unknown[0x20];
    uint8_t fingerTemplate[kTemplatePiece];  // of that finger, if it changed
    uint32_t templateSize;
    uint8_t unused[0xfa040 - 0x8c03c];
    uint8_t token[kTokenSize];
    uint32_t tokenIsSigned;
};
static_assert(sizeof(IdentifyCaptureResponse) == 0xfa0c0);

struct GTS6LWIFI_MESSAGE CancelCommand {
    Command command;
    uint32_t what;
};
static_assert(sizeof(CancelCommand) == 0x40);

struct GTS6LWIFI_MESSAGE ControlCommand {
    Command command;
    uint32_t argument;
    Control control;
    char user[kUserNameSize];
    uint8_t data[kMaxControlData];
    uint32_t dataSize;
};
static_assert(sizeof(ControlCommand) == 0xfa140);

struct GTS6LWIFI_MESSAGE ControlResponse {
    Step next;
    uint32_t result;
    uint8_t unknown[4];
    uint8_t data[kMaxControlData];
    uint32_t dataSize;  // before the answer, how much there may be
};
static_assert(sizeof(ControlResponse) == 0xfa040);

struct GTS6LWIFI_MESSAGE TokenCommand {
    Command command;
    uint8_t token[kTokenSize];
    uint32_t operation;
    uint8_t secureId[kMaxSecureId];
    uint32_t secureIdSize;
};
static_assert(sizeof(TokenCommand) == 0x480);

struct GTS6LWIFI_MESSAGE TokenResponse {
    Step next;
    uint32_t result;
    uint8_t secureId[kMaxSecureId];
    uint32_t secureIdSize;
};
static_assert(sizeof(TokenResponse) == 0x440);

struct GTS6LWIFI_MESSAGE SetTokenKeyCommand {
    Command command;
    uint8_t key[kMaxTokenKey];
    uint32_t keySize;
};
static_assert(sizeof(SetTokenKeyCommand) == 0x440);

struct GTS6LWIFI_MESSAGE SetTokenKeyResponse {
    Step next;
    uint32_t result;
    uint8_t key[0x80000];
    uint32_t keySize;
};
static_assert(sizeof(SetTokenKeyResponse) == 0x80040);

#undef GTS6LWIFI_MESSAGE

}  // namespace gts6lwifi::dualfp
