#
# Copyright (C) 2026 The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

# Much of this follows device/linaro/dragonboard (db845c), the AOSP board
# that runs android-mainline kernels with mainline graphics, and reuses its
# graphics configuration and Qualcomm userspace helpers.

LOCAL_PATH := device/samsung/gts6lwifi

TARGET_HARDWARE := gts6lwifi

# The kernel (Image with the DTB appended, as Samsung's bootloader wants it)
# and dtbo.img come from the kernel port's CI:
#   https://github.com/SputnikRocket/linux-android-gts6lwifi
TARGET_KERNEL_DIR ?= device/samsung/gts6lwifi-kernel
ifeq ($(wildcard $(TARGET_KERNEL_DIR)/Image-dtb),)
  $(warning Missing $(TARGET_KERNEL_DIR)/Image-dtb: see device/samsung/gts6lwifi/README.md)
endif

$(call inherit-product, $(SRC_TARGET_DIR)/product/updatable_apex.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)
# Settings in two panes, and apps' activities side by side
$(call inherit-product, $(SRC_TARGET_DIR)/product/large_screen_common.mk)
# The tablet has 6 GiB of RAM (8 GiB in the 256 GB model): AOSP's heap sizes
# for it
$(call inherit-product, frameworks/native/build/phone-xhdpi-6144-dalvik-heap.mk)

# The tablet launched with Android 9 (28), but nothing here comes from that
# release: the vendor partition is all new, so it follows what Android 17 asks
# of devices that launch with it, as Cuttlefish does (db845c, also from
# Android 9's time, has 36). With 28, the build brings back HIDL's service
# managers and leaves out checks, and Android turns off what old vendor
# partitions couldn't do.
PRODUCT_SHIPPING_API_LEVEL := 37

# Logical partitions within the stock ones, or with TARGET_USES_SUPER=false,
# the stock layout (see BoardConfig.mk)
TARGET_USES_SUPER ?= true
PRODUCT_USE_DYNAMIC_PARTITIONS := $(TARGET_USES_SUPER)
# AOSP's super.img is for a super whose table is on a partition named super.
# Android.mk makes this tablet's.
PRODUCT_BUILD_SUPER_PARTITION := false
# Size system.img and vendor.img to their contents
PRODUCT_USE_DYNAMIC_PARTITION_SIZE := true
# Android 17's compatibility matrices know kernels up to 6.18
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false

PRODUCT_CHARACTERISTICS := tablet
PRODUCT_AAPT_PREF_CONFIG := xhdpi

# The SoC, in Qualcomm's terms (Build.SOC_MANUFACTURER, Build.SOC_MODEL)
PRODUCT_VENDOR_PROPERTIES += \
    ro.soc.manufacturer=QTI \
    ro.soc.model=SM8150

# The charger mode's screen (minui): 32-bit buffers. Without a format, minui
# makes 16-bit (RGB565) ones but still draws 32-bit pixels into them, which
# showed as white bars and then overran the buffer.
PRODUCT_VENDOR_PROPERTIES += \
    ro.minui.pixel_format=RGBX_8888

# Everything for this hardware is on the vendor partition, so that a generic
# system image (GSI) runs on it too: the framework's settings come from a
# vendor overlay, not from overlays built into the system's framework.
PRODUCT_PACKAGES += \
    BluetoothOverlayGts6lwifi \
    FrameworkOverlayGts6lwifi \
    SettingsOverlayGts6lwifi \
    SettingsProviderOverlayGts6lwifi \
    SystemUIOverlayGts6lwifi \
    TetheringOverlayGts6lwifi

# Android doesn't start if a privileged app asks for a permission that no list
# gives it, as on Cuttlefish. A new privileged app needs its list (see
# permissions/). To only log it, set this to log.
PRODUCT_VENDOR_PROPERTIES += \
    ro.control_privapp_permissions=enforce

# Wallpaper & style: colours, the lock screen's clock and shortcuts, icons
PRODUCT_PACKAGES += \
    ThemePicker \
    preinstalled-packages-platform-aosp-product.xml \
    privapp-permissions-gts6lwifi-wallpaper.xml

# The tablet's own settings, in Settings (settings/): on system_ext, so
# absent under a generic system image, where they stay off
PRODUCT_PACKAGES += \
    Gts6lwifiSettings

# Keeps the interface's brightness under HDR with the sunlight boost on, and
# tells the touchscreen of an external display: loaded by the display service,
# from the path in the framework's overlay. Not in
# PRODUCT_STANDALONE_SYSTEM_SERVER_JARS: the build looks for those outside of
# any Soong namespace, and this tree is one.
PRODUCT_PACKAGES += \
    gts6lwifi-display-plugin

PRODUCT_SOONG_NAMESPACES += \
    device/samsung/gts6lwifi \
    device/linaro/dragonboard

# Linaro vendor package, for its Mesa prebuilts, which the build only uses
# with TARGET_BUILD_MESA=false (see BoardConfig.mk and Android.mk):
#   ./device/linaro/dragonboard/fetch-vendor-package.sh
# Not its linux-firmware namespace: Soong makes install rules for every
# module of an exported namespace, and its qca/ Bluetooth files would
# collide with Samsung's. The two linux-firmware files used here are in
# firmware/.
include device/linaro/dragonboard/vendor-package-ver.mk
ifeq ($(TARGET_BUILD_MESA),false)
ifeq ($(wildcard $(LINARO_VENDOR_PATH)shared/$(EXPECTED_LINARO_VENDOR_VERSION)),)
  $(warning Missing the Linaro vendor package: run ./device/linaro/dragonboard/fetch-vendor-package.sh)
endif
endif

#
# Kernel, boot and storage
#
ifeq ($(TARGET_USES_SUPER),true)
GTS6LWIFI_FSTAB := fstab.gts6lwifi
else
GTS6LWIFI_FSTAB := fstab.gts6lwifi.static
endif
PRODUCT_COPY_FILES += \
    $(TARGET_KERNEL_DIR)/Image-dtb:kernel \
    $(LOCAL_PATH)/$(GTS6LWIFI_FSTAB):$(TARGET_COPY_OUT_RAMDISK)/first_stage_ramdisk/fstab.$(TARGET_HARDWARE) \
    $(LOCAL_PATH)/$(GTS6LWIFI_FSTAB):$(TARGET_COPY_OUT_VENDOR)/etc/fstab.$(TARGET_HARDWARE) \
    $(LOCAL_PATH)/init.gts6lwifi.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.$(TARGET_HARDWARE).rc \
    $(LOCAL_PATH)/init.gts6lwifi.usb.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.$(TARGET_HARDWARE).usb.rc \
    $(LOCAL_PATH)/ueventd.gts6lwifi.rc:$(TARGET_COPY_OUT_VENDOR)/etc/ueventd.rc

# vold only mounts exFAT, which microSD cards above 32 GB and many USB sticks
# come with, if it finds both of these
PRODUCT_PACKAGES += \
    fsck.exfat \
    mkfs.exfat

# Compressed swap (zram), half the size of the RAM, which Android's memory
# management daemon sets up once the boot is complete. While the tablet is idle,
# it compresses again, with zstd, what lz4 hardly could and what has not been
# used for hours: smaller, but slower to read back.
PRODUCT_VENDOR_PROPERTIES += \
    mmd.zram.enabled=true \
    mmd.zram.comp_algorithm=lz4 \
    mmd.zram.recompression.enabled=true \
    mmd.zram.recompression.algorithm=zstd

#
# Graphics: Mesa freedreno (OpenGL ES 3.2) and turnip (Vulkan 1.3) on the MSM
# DRM driver, upstream's (BoardConfig.mk), with drm_hwcomposer and minigbm,
# as on db845c
#
$(call inherit-product, device/linaro/dragonboard/shared/graphics/drm_hwcomposer/device.mk)
$(call inherit-product, device/linaro/dragonboard/shared/graphics/minigbm_msm/device.mk)

PRODUCT_PACKAGES += \
    libEGL_mesa \
    libGLESv1_CM_mesa \
    libGLESv2_mesa \
    libgallium_dri \
    vulkan.freedreno

# Adreno 640: SQE microcode (shared with the A630) and GMU firmware. The
# zap shader is the device's own, from the firmware partition.
PRODUCT_PACKAGES += \
    gts6lwifi_a630_sqe.fw \
    a640_gmu.bin \
    gts6lwifi_apnhlos_firmware

# OpenGL ES 3.2 with the Android extension pack, and Vulkan 1.3 at feature
# level 1, which freedreno and turnip support on the A640. The dEQP levels
# are what Vulkan 1.3 requires at least.
#
# The UI renders with Vulkan, which draws for the panel's orientation: the
# display controller can't rotate by 90 degrees, so with OpenGL ES the GPU
# composed every frame in portrait. To try OpenGL ES, setprop
# debug.hwui.renderer skiagl, then restart the framework (stop; start).
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.egl=mesa \
    ro.hardware.vulkan=freedreno \
    ro.opengles.version=196610

TARGET_USES_VULKAN := true

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.opengles.aep.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.opengles.aep.xml \
    frameworks/native/data/etc/android.software.opengles.deqp.level-2022-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.opengles.deqp.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.compute-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.compute.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-1.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version.xml \
    frameworks/native/data/etc/android.software.vulkan.deqp.level-2022-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.vulkan.deqp.level.xml

# Turning UBWC compression off for every graphics buffer, to compare when
# chasing GPU faults: setprop persist.vendor.gts6lwifi.ubwc 0, then reboot
# (init.gts6lwifi.rc)

# UBWC for the pictures of videos too, off until it has been tried on the
# tablet: the decoder then writes each picture once, not twice, and the display
# controller and the GPU read less. To try it:
# setprop persist.vendor.gts6lwifi.video_ubwc 1, then reboot

# The MSM display driver takes over from simpledrm (the bootloader's splash)
# but keeps DRM minor 1: there is no card0 for drm_hwcomposer to start from.
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.device=/dev/dri/card1

# HDR (HDR10 and HLG) and wide colour. The panel takes neither as a signal:
# HDR is tone-mapped, to Display P3, which is the panel's native gamut to
# within a few percent, and the composer switches the panel between that (the
# driver's auto) and the stock calibration's sRGB. The display controller
# converts each window's colours, with the curves that SurfaceFlinger has the
# GPU use otherwise: convert_layer_colors, for which the kernel has to offer
# colour pipelines (without them, the GPU goes on doing it). All this is in
# patches/external/drm_hwcomposer. The luminance is stock's, from its panel's
# device tree: at most, at most on average, and black, in nits.
PRODUCT_VENDOR_PROPERTIES += \
    ro.surface_flinger.has_HDR_display=true \
    ro.surface_flinger.has_wide_color_display=true \
    ro.vendor.hwc.drm.convert_layer_colors=true \
    ro.vendor.hwc.drm.panel_color_mode_path=/sys/bus/mipi-dsi/devices/ae94000.dsi.0/screen_mode \
    ro.vendor.hwc.drm.panel_color_modes=native:auto,srgb:srgb,display_p3:auto \
    ro.vendor.hwc.drm.panel_hdr_luminance=564.3,200,0.6134

# The panel is lit at the backlight's level 0, its darkest (2 nits), where
# the composer otherwise starts at level 1
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.hwc.drm.backlight_lit_at_zero=true

# 2560x1600 on 10.5": 287 dpi
PRODUCT_VENDOR_PROPERTIES += \
    ro.sf.lcd_density=320

# Blurred backgrounds, for the notification shade, the power menu and other
# windows that ask for it. "Reduce blur effects", in Settings' accessibility
# pages, turns them off.
PRODUCT_VENDOR_PROPERTIES += \
    ro.surface_flinger.supports_background_blur=1

# The panel's brightness in nits, and stock's default and thermal limits,
# for the display manager
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/display/display_port_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/displayconfig/display_port_0.xml

#
# Device features: AOSP's for tablets, and more. Freeform windows are for the
# desktop, on the tablet's display and an external one
# (config_isDesktopModeSupported in the framework overlay): the window manager
# only lets a display host a desktop when the device has this feature. MIDI is
# over USB, both ways, and Bluetooth LE: Android only starts its MIDI service
# with this feature.
#
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/tablet_core_hardware.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/tablet_core_hardware.xml \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml \
    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml \
    frameworks/native/data/etc/android.hardware.usb.host.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.host.xml \
    frameworks/native/data/etc/android.software.freeform_window_management.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.freeform_window_management.xml \
    frameworks/native/data/etc/android.software.midi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.midi.xml

#
# HALs. KeyMint and Gatekeeper are the software implementations, as on db845c.
# With GTS6LWIFI_SECURE_KEYS=true they are Samsung's trusted application in the
# secure world (keymint/README.md). That one is not the default until it has
# proven itself on the tablet. Neither reads the other's keys, so /data has to
# be erased when changing this.
#
GTS6LWIFI_SECURE_KEYS ?= false
ifeq ($(GTS6LWIFI_SECURE_KEYS),true)
PRODUCT_PACKAGES += \
    android.hardware.security.keymint-service.gts6lwifi

# The fingerprint sensor under the display (fingerprint/README.md). Its
# application's tokens only count for keys of that KeyMint.
PRODUCT_PACKAGES += \
    android.hardware.biometrics.fingerprint-service.gts6lwifi

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.fingerprint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.fingerprint.xml

# The application can't make keys that only work early at boot, which
# keystore2 would take by default: it uses one up at each boot instead
PRODUCT_VENDOR_PROPERTIES += \
    ro.keystore.boot_level_key.strategy=TRUSTED_ENVIRONMENT:MAX_USES_PER_BOOT
else
PRODUCT_PACKAGES += \
    com.android.hardware.keymint.rust_nonsecure \
    com.android.hardware.gatekeeper.nonsecure

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.keystore.app_attest_key.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.keystore.app_attest_key.xml
endif

# Health: AOSP's HAL, which reads the power supplies: the battery's fuel
# gauge (the SM5705's), and the USB port (the SM5705 MUIC's). This tablet's
# build of it also counts the battery's charge cycles (health/).
PRODUCT_PACKAGES += \
    android.hardware.health-service.gts6lwifi

# The vibrator, through its force feedback input device (vibrator/)
PRODUCT_PACKAGES += \
    android.hardware.vibrator-service.gts6lwifi

# Location: the modem's GNSS engine, through its QMI service (gnss/).
# gps_debug.conf tells the framework where to download predicted orbits.
PRODUCT_PACKAGES += \
    android.hardware.gnss-service.gts6lwifi

PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/gnss/gps_debug.conf:$(TARGET_COPY_OUT_VENDOR)/etc/gps_debug.conf \
    frameworks/native/data/etc/android.hardware.location.gps.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.location.gps.xml

# USB-C: this tablet's USB HAL (usb/), which follows the kernel's Type-C port
# (the S2MM005's), switches its roles, turns USB data off when Android asks
# for it, and tells of moisture in the connector. The kernel does the host
# mode itself.
PRODUCT_PACKAGES += \
    android.hardware.usb-service.gts6lwifi

# What the tablet is to a computer: the USB gadget HAL (usb/gadget/), over the
# functions in init.gts6lwifi.usb.rc. The webcam is AOSP's DeviceAsWebcam app,
# accessory mode its aoad (with a patch from patches/build/release): both only
# start with these properties.
PRODUCT_PACKAGES += \
    android.hardware.usb.gadget-service.gts6lwifi

PRODUCT_VENDOR_PROPERTIES += \
    ro.usb.userspace.aoa.enabled=true \
    ro.usb.uvc.enabled=true

# Power and thermal: the Pixel HALs (pixel/, as AOSP last released them),
# configured for this tablet. Power: libperfmgr's, which raises and caps the
# CPU and GPU frequencies for Android's hints (power/powerhint.json, with
# Google's SM8150 values) and boosts the threads of hint sessions (ADPF), and
# caps them for the skin's heat, as the thermal HAL tells it.
# Thermal: the kernel's thermal zones, and the skin temperature estimated from
# the board's thermistors (thermal/thermal_info_config.json).
PRODUCT_SOONG_NAMESPACES += \
    hardware/google/interfaces
PRODUCT_PACKAGES += \
    android.hardware.power-service.pixel-libperfmgr \
    android.hardware.thermal-service.pixel \
    thermal_symlinks
PRODUCT_PACKAGES_DEBUG += \
    sendhint
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/power/powerhint.json:$(TARGET_COPY_OUT_VENDOR)/etc/powerhint.json \
    $(LOCAL_PATH)/thermal/thermal_info_config.json:$(TARGET_COPY_OUT_VENDOR)/etc/thermal_info_config.json
# Power statistics: how long the SoC, its processors and its larger devices
# were in their power states, as the kernel measures it (powerstats/)
PRODUCT_PACKAGES += \
    android.hardware.power.stats-service.gts6lwifi
# Hint sessions for SurfaceFlinger's and the UI renderer's threads
PRODUCT_VENDOR_PROPERTIES += \
    debug.sf.enable_adpf_cpu_hint=true \
    debug.hwui.use_hint_manager=true

PRODUCT_PACKAGES += \
    android.hardware.drm-service.clearkey

# Audio: AOSP's AIDL audio HAL, with this device's primary module (audio/):
# the four speakers, which play stereo, or each its own part of 5.1 and the
# like, as the screen is turned. Android
# reports the screen's rotation to the HAL when ro.audio.monitorRotation is
# set. The Bluetooth, USB and remote submix modules, and the effects (in
# AOSP's audio APEX, whose core service this device's replaces), are AOSP's:
# headphones play without the speakers' tuning; Bluetooth ones with the surround
# sound, and USB ones by the ADSP, if the user turned that on.
PRODUCT_PACKAGES += \
    com.android.hardware.audio \
    com.android.hardware.audio.gts6lwifi \
    android.hardware.audio.service-aidl.gts6lwifi.rc \
    gts6lwifi_audio_policy_configuration.xml

# Music plays from the deep buffer output, which the audio policy only picks
# for it with audio.deep_buffer.media: the primary output, with its fast
# mixer, is for low-latency tracks and the system's sounds.
PRODUCT_VENDOR_PROPERTIES += \
    audio.deep_buffer.media=true \
    ro.audio.monitorRotation=true

# The volume steps are AOSP's, but for media on the speakers, which has
# stock's (audio/audio_policy_volumes.xml).
USE_XML_AUDIO_POLICY_CONF := 1
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/audio/audio_effects_config.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects_config.xml \
    $(LOCAL_PATH)/audio/bluetooth_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/usb_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/usb_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml \
    $(LOCAL_PATH)/audio/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml

# Media: the software codecs, with db845c's (board independent) configuration
PRODUCT_COPY_FILES += \
    device/linaro/dragonboard/etc/media_codecs.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_video.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_video.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_audio.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_audio.xml

PRODUCT_VENDOR_PROPERTIES += \
    media.c2.hal.selection=aidl \
    debug.stagefright.c2inputsurface=-1

# Media: the hardware video codecs (Venus), as Codec2's
# V4L2 components from external/v4l2_codec2, served as the AIDL component
# store "default" (media/), with stock's codecs' limits. The V4L2 components'
# allocators (the plugin store) have to be in Codec2's pool mask.
PRODUCT_SOONG_NAMESPACES += external/v4l2_codec2
PRODUCT_PACKAGES += \
    android.hardware.media.c2-service.gts6lwifi \
    libc2plugin_store
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/media/media_codecs_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.v4l2_codec2.decode_concurrent_instances=16 \
    ro.vendor.v4l2_codec2.encode_concurrent_instances=16 \
    debug.stagefright.c2-poolmask=0xf50000

# Cameras: upstream libcamera, with its software ISP for the camera
# subsystem's raw frames and stock's ISP tuning (camera/), built once its
# checkout is set up (camera/libcamera/README.md), and the camera HAL over it
# (camera/hal). There is no flash. `cam` (userdebug) captures from the shell.
# libcamera logs to logcat with LIBCAMERA_LOG_FILE=syslog.
ifneq ($(wildcard external/libcamera-upstream/Android.bp),)
PRODUCT_SOONG_NAMESPACES += external/libcamera-upstream
$(call soong_config_set_bool,gts6lwifi,libcamera,true)
PRODUCT_PACKAGES += \
    android.hardware.camera.provider-service.gts6lwifi \
    libcamera \
    ipa_softisp \
    libcamera_softisp_uncalibrated.yaml \
    gts6lwifi_libcamera_tuning_s5k3m5 \
    gts6lwifi_libcamera_tuning_s5k4ha \
    gts6lwifi_libcamera_tuning_s5k5e9
PRODUCT_PACKAGES_DEBUG += cam
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/camera/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml \
    frameworks/native/data/etc/android.hardware.camera.autofocus.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.autofocus.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml \
    frameworks/native/data/etc/android.hardware.camera.manual_postprocessing.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.manual_postprocessing.xml \
    frameworks/native/data/etc/android.hardware.camera.manual_sensor.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.manual_sensor.xml \
    frameworks/native/data/etc/android.hardware.camera.raw.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.raw.xml
endif

#
# Remote processors: the kernel has the protection domain mapper and the
# QRTR name service built in; the modem (which also runs the WLAN firmware)
# needs rmtfs for its file system, and a TFTP server for its configuration
# and the WLAN firmware's image: upstream tqftpserv (tqftpserv/), which
# serves them as this modem's firmware asks.
#
PRODUCT_PACKAGES += \
    rmtfs \
    tqftpserv-gts6lwifi

#
# Sensors: Qualcomm's sensor core, on the SLPI. hexagonrpcd serves it its
# files: its configuration, and the registry stock generated from it, on
# the persist partition (mounted read-only). qrtr-lookup lists the QRTR
# services, the sensor core's among them (400).
#
PRODUCT_PACKAGES += \
    gts6lwifi_hexagonrpcd \
    gts6lwifi_hexagonrpcd.rc \
    gts6lwifi_hexagonrpcd_sensors_config \
    gts6lwifi_hexagonrpcd_sns_reg_conf \
    gts6lwifi_hexagonrpcd_sensors_registry \
    gts6lwifi_hexagonrpcd_sns_reg_version \
    gts6lwifi_hexagonrpcd_hw_platform \
    gts6lwifi_hexagonrpcd_soc_id \
    gts6lwifi_hexagonrpcd_ssc_core

# The sensors HAL: AOSP's multi-HAL, with this device's sub-HALs, which
# hals.conf lists: for the sensor core (sensors/hal), for the grip sensors and
# the touchscreen's tap with the screen off, which the kernel drives
# (sensors/grip, sensors/tap), and for the S Pen (sensors/spen).
# AOSP's own brings the sensors of Bluetooth and USB devices, such as
# headphones that track the head.
PRODUCT_PACKAGES += \
    android.hardware.sensors-service.multihal \
    sensors.dynamic_sensor_hal \
    sensors.grip.gts6lwifi \
    sensors.spen.gts6lwifi \
    sensors.ssc.gts6lwifi \
    sensors.ssc.gts6lwifi.hals.conf \
    sensors.tap.gts6lwifi

# The sensors stock declares (as LineageOS's tree for the LTE model does), and
# head trackers
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.sensor.dynamic.head_tracker.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.dynamic.head_tracker.xml \
    frameworks/native/data/etc/android.hardware.sensor.gyroscope.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.gyroscope.xml \
    frameworks/native/data/etc/android.hardware.sensor.light.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.light.xml \
    frameworks/native/data/etc/android.hardware.sensor.stepcounter.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.stepcounter.xml \
    frameworks/native/data/etc/android.hardware.sensor.stepdetector.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.stepdetector.xml

PRODUCT_PACKAGES_DEBUG += \
    qrtr-lookup

#
# The secure world's trusted applications: the daemon that serves them their
# files, and their loader (qsee-supplicant/README.md). For debugging only,
# unless something in Android uses one of them: that brings them along.
#
PRODUCT_PACKAGES_DEBUG += \
    gts6lwifi_qsee-supplicant \
    gts6lwifi_qsee-app-loader

#
# Wireless: the WCN3998 (Wi-Fi 5 and Bluetooth 5). Its WLAN firmware runs on
# the modem DSP. Samsung's firmware for both (the modem's, from the modem
# partition; the WLAN firmware, signed for this device, the WLAN board data
# and the Bluetooth firmware and NVM, from the stock vendor partition) can't
# be in this repository: extract-files.sh copies it from the tablet's own
# stock partitions (see README.md), and lists it in gts6lwifi-vendor.mk.
#
GTS6LWIFI_BLOBS_DIR ?= vendor/samsung/gts6lwifi
ifneq ($(wildcard $(GTS6LWIFI_BLOBS_DIR)/gts6lwifi-vendor.mk),)
  PRODUCT_SOONG_NAMESPACES += $(GTS6LWIFI_BLOBS_DIR)
  include $(GTS6LWIFI_BLOBS_DIR)/gts6lwifi-vendor.mk
else
  $(warning Missing $(GTS6LWIFI_BLOBS_DIR): no Wi-Fi or Bluetooth without Samsung's firmware; run device/samsung/gts6lwifi/extract-files.sh)
endif

# ath10k's description of the WCN3990 family's firmware (linux-firmware),
# and the regulatory database for cfg80211
PRODUCT_PACKAGES += \
    gts6lwifi_firmware-5.bin \
    gts6lwifi_regulatory.db

# The S Pen: its app, for the pen's button and battery over Bluetooth (spen/),
# on system_ext, and the keys of its digitizer
PRODUCT_PACKAGES += \
    Gts6lwifiSPen
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/input/Wacom_W9021_Digitizer.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/Wacom_W9021_Digitizer.kl

# The keyboard cover: the image of the FPGA it is behind, which its driver
# loads, and its input devices' configuration
PRODUCT_PACKAGES += \
    gts6lwifi_pogo_gts5l.fw
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/input/Vendor_04e8_Product_a035.idc:$(TARGET_COPY_OUT_VENDOR)/usr/idc/Vendor_04e8_Product_a035.idc \
    $(LOCAL_PATH)/input/Vendor_04e8_Product_a035.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/Vendor_04e8_Product_a035.kl

# Wi-Fi, hotspot (hostapd) and Wi-Fi Direct (wpa_supplicant's P2P device).
# AOSP's Wi-Fi HAL, with this device's vendor library over nl80211
# (wifi/hal): Android sets the country code through it, which it must before
# it starts an access point on 5 GHz.
PRODUCT_PACKAGES += \
    android.hardware.wifi-service \
    hostapd \
    libwifi-hal-gts6lwifi \
    libwpa_client \
    WifiOverlayGts6lwifi \
    wpa_supplicant \
    wpa_supplicant.conf

PRODUCT_VENDOR_PROPERTIES += \
    wifi.direct.interface=p2p-dev-wlan0

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.wifi.aware.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.aware.xml \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml \
    frameworks/native/data/etc/android.hardware.wifi.direct.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.direct.xml \
    frameworks/native/data/etc/android.hardware.wifi.passpoint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.passpoint.xml \
    frameworks/native/data/etc/android.hardware.wifi.rtt.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.rtt.xml \
    $(LOCAL_PATH)/wifi/wpa_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant_overlay.conf \
    $(LOCAL_PATH)/wifi/p2p_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/p2p_supplicant_overlay.conf

# Bluetooth, through the kernel's HCI user channel; bdaddr (db845c's) gives
# the controller its factory address at boot (set_bdaddr.sh). A2DP audio goes
# through the audio HAL's Bluetooth module (above).
PRODUCT_PACKAGES += \
    android.hardware.bluetooth-service.default \
    bdaddr \
    set_bdaddr.sh

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml

# The Bluetooth profiles, which the stack only enables when told to (db845c's
# set, less the ones that need a SIM or telephony: SIM access and the message
# server), and the class of device: networking, capturing and object
# transfer services, computer, tablet. No LE Audio: the controller has no
# isochronous channels, which it needs. The battery service client, which
# shows LE devices' battery levels, isn't LE Audio: it's on. The user may add
# the profiles of a speaker (init.gts6lwifi.rc), with which the tablet plays the
# sound of the phones it is paired with.
PRODUCT_VENDOR_PROPERTIES += \
    bluetooth.device.class_of_device=26,1,28 \
    bluetooth.profile.a2dp.source.enabled=true \
    bluetooth.profile.asha.central.enabled=true \
    bluetooth.profile.avrcp.target.enabled=true \
    bluetooth.profile.bas.client.enabled=true \
    bluetooth.profile.hfp.ag.enabled=true \
    bluetooth.profile.hid.device.enabled=true \
    bluetooth.profile.hid.host.enabled=true \
    bluetooth.profile.mcp.server.enabled=true \
    bluetooth.profile.opp.enabled=true \
    bluetooth.profile.pan.nap.enabled=true \
    bluetooth.profile.pan.panu.enabled=true \
    bluetooth.profile.pbap.server.enabled=true

# Calls (HFP): the controller has a link to the ADSP for their sound, which
# nothing here drives. It goes over HCI instead, as the rest does: the stack
# encodes mSBC and LC3 (the controller CVSD), and the audio HAL's Bluetooth
# module has the streams, by which Android opens and closes the link.
PRODUCT_VENDOR_PROPERTIES += \
    bluetooth.hfp.software_datapath.enabled=true \
    bluetooth.sco.managed_by_audio=true

# The stack has Opus, but off by default. The property isn't one that /vendor
# may set. AAC and the codecs above it are still preferred. A patch keeps it if
# the user picks it (patches/packages/modules/Bluetooth).
PRODUCT_PRODUCT_PROPERTIES += \
    persist.bluetooth.opus.enabled=true

DEVICE_MANIFEST_FILE := $(LOCAL_PATH)/manifest.xml
DEVICE_PRODUCT_COMPATIBILITY_MATRIX_FILE := $(LOCAL_PATH)/compatibility_matrix.xml

# adb asks to trust a computer on the screen, which may not work yet. Keys
# put in $(GTS6LWIFI_LOCAL_DIR)/adb_keys (adbkey.pub files, one per line;
# kept out of this repository) are trusted from the first boot.
GTS6LWIFI_LOCAL_DIR ?= device/samsung/gts6lwifi-local
ifneq ($(wildcard $(GTS6LWIFI_LOCAL_DIR)/adb_keys),)
  PRODUCT_ADB_KEYS := $(GTS6LWIFI_LOCAL_DIR)/adb_keys
endif

PRODUCT_HOST_PACKAGES += \
    mkbootimg
