/* SPDX-License-Identifier: Apache-2.0 */
/*
 * libcamera sensor helpers for this tablet's Samsung ISOCELL sensors, which
 * libcamera has none for: the rear S5K3M5 and S5K5E9, and the front S5K4HA.
 * Built into the software ISP's IPA module with libipa, whose factory they
 * register with, as its own helpers do.
 *
 * All three take a linear analogue gain code, the gain times 32, from 1x
 * (32) to 16x (512), as their kernel drivers' V4L2_CID_ANALOGUE_GAIN
 * passes it, and have a pedestal of 64 at 10 bits.
 */

#include "libipa/camera_sensor_helper.h"

namespace libcamera {

namespace ipa {

class CameraSensorHelperSamsungIsocell : public CameraSensorHelper
{
public:
	CameraSensorHelperSamsungIsocell()
	{
		/* 64 at 10 bits, in libcamera's 16-bit scale */
		blackLevel_ = 4096;
		gain_ = AnalogueGainLinear{ 1, 0, 0, 32 };
	}
};

class CameraSensorHelperS5k3m5 : public CameraSensorHelperSamsungIsocell
{
};
REGISTER_CAMERA_SENSOR_HELPER("s5k3m5", CameraSensorHelperS5k3m5)

class CameraSensorHelperS5k4ha : public CameraSensorHelperSamsungIsocell
{
};
REGISTER_CAMERA_SENSOR_HELPER("s5k4ha", CameraSensorHelperS5k4ha)

class CameraSensorHelperS5k5e9 : public CameraSensorHelperSamsungIsocell
{
};
REGISTER_CAMERA_SENSOR_HELPER("s5k5e9", CameraSensorHelperS5k5e9)

} /* namespace ipa */

} /* namespace libcamera */
