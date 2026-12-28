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

# Architecture: Qualcomm SM8150 (Snapdragon 855), Kryo 485
TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-2a-dotprod
TARGET_CPU_VARIANT := cortex-a76
TARGET_CPU_ABI := arm64-v8a

TARGET_BOOTLOADER_BOARD_NAME := gts6lwifi
TARGET_BOARD_PLATFORM := sm8150
TARGET_NO_BOOTLOADER := true
TARGET_NO_RECOVERY := true

#
# Boot image. Samsung's bootloader (Qualcomm ABL) takes a header v1 boot
# image with the DTB appended to the kernel (Image-dtb) and the stock
# offsets, and adds its own command line (serial number, boot device,
# verified boot state) after ours.
#
TARGET_NO_KERNEL := false
TARGET_KERNEL_DIR ?= device/samsung/gts6lwifi-kernel
BOARD_BOOT_HEADER_VERSION := 1
BOARD_KERNEL_PAGESIZE := 4096
BOARD_KERNEL_BASE := 0x00000000
BOARD_MKBOOTIMG_ARGS := \
    --header_version $(BOARD_BOOT_HEADER_VERSION) \
    --kernel_offset 0x00008000 \
    --ramdisk_offset 0x00000000 \
    --second_offset 0x00000000 \
    --tags_offset 0x01e00000 \
    --board SRPSD11A005
BOARD_PREBUILT_DTBOIMAGE := $(TARGET_KERNEL_DIR)/dtbo.img

# The kernel modules, from the same kernel build as Image-dtb, in
# $(TARGET_KERNEL_DIR)/modules: the drivers that load firmware from /vendor
# when they probe. init.gts6lwifi.rc loads them once /vendor is mounted.
#  - the remote processors' loader (qcom_q6v5_pas and what it needs): the
#    ADSP, CDSP, SLPI and modem firmware
#  - the Wi-Fi stack (cfg80211, mac80211, ath10k and what they need): the
#    regulatory database, the WLAN firmware's description and board data
#  - Bluetooth's UART driver (hci_uart, with btqca): the controller's
#    firmware and NVM
#  - the keyboard cover's driver (samsung-ef-dt860, with matrix-keymap): the
#    image of the FPGA it is behind
#  - the video codec's driver (venus-core, with its decoder and encoder):
#    the video firmware
#  - the camera subsystem (qcom-camss), loaded after the video codec, so
#    that Venus gets /dev/video0 and 1: v4l2_codec2 only looks for its
#    devices among /dev/video0 to 9
#  - the secure world's trusted applications (qseecomtee, with tee), which
#    init only loads with a HAL that uses them: keymint/README.md
GTS6LWIFI_KERNEL_MODULES := \
    qcom_pil_info.ko \
    qcom_common.ko \
    qcom_q6v5.ko \
    qcom_q6v5_pas.ko \
    libarc4.ko \
    cfg80211.ko \
    mac80211.ko \
    ath.ko \
    ath10k_core.ko \
    ath10k_snoc.ko \
    btqca.ko \
    hci_uart.ko \
    matrix-keymap.ko \
    samsung-ef-dt860.ko \
    venus-core.ko \
    venus-dec.ko \
    venus-enc.ko \
    qcom-camss.ko \
    tee.ko \
    qseecomtee.ko
BOARD_VENDOR_KERNEL_MODULES := \
    $(wildcard $(addprefix $(TARGET_KERNEL_DIR)/modules/,$(GTS6LWIFI_KERNEL_MODULES)))
# The kernel CI strips them already; stripping again drops their signatures
BOARD_DO_NOT_STRIP_VENDOR_MODULES := true
ifneq ($(words $(BOARD_VENDOR_KERNEL_MODULES)),$(words $(GTS6LWIFI_KERNEL_MODULES)))
  $(warning Missing kernel modules in $(TARGET_KERNEL_DIR)/modules (no remote processors, Wi-Fi, Bluetooth, keyboard cover, video codec, cameras or trusted applications): see device/samsung/gts6lwifi/README.md)
endif
BOARD_BOOTIMAGE_PARTITION_SIZE := 67108864
BOARD_DTBOIMG_PARTITION_SIZE := 10485760

# At most 511 bytes in all, with what a diagnostic build adds: the
# bootloader ignores the header's extra_cmdline, where mkbootimg puts the
# rest of a longer line
BOARD_KERNEL_CMDLINE := \
    androidboot.hardware=gts6lwifi \
    androidboot.boot_devices=soc@0/1d84000.ufshc \
    androidboot.verifiedbootstate=orange \
    firmware_class.path=/vendor/firmware \
    printk.devkmsg=on \
    deferred_probe_timeout=30 \
    console=tty0 \
    fbcon=font:TER16x32
# Samsung keeps a RAM log the bootloader copies to the debug partition
BOARD_KERNEL_CMDLINE += sec_log=0x200000@0xC1600000
# The bootloader only acts on a restart reason ("reboot recovery", "reboot
# bootloader") after a warm reset: PSCI SYSTEM_RESET2, not mainline's cold
# SYSTEM_RESET
BOARD_KERNEL_CMDLINE += reboot=warm
# From GKI's own command line, of which the kernel only keeps
# arm64.no32bit_el0: no pressure accounting for each cgroup, as
# Android only reads the whole system's, and no memory for the stack traces of
# debugging options that are off
BOARD_KERNEL_CMDLINE += cgroup_disable=pressure stack_depot_disable=on
# Where init restarts to when it can't go on: TWRP, with adb and one step from
# the next boot, rather than the bootloader, which is Samsung's download mode
BOARD_KERNEL_CMDLINE += androidboot.init_fatal_reboot_target=recovery
# SELinux enforces its policy. TARGET_SELINUX_PERMISSIVE=true has it only log
# what it would deny, on userdebug and eng builds: a user build ignores this
# (see README.md).
TARGET_SELINUX_PERMISSIVE ?= false
ifeq ($(TARGET_SELINUX_PERMISSIVE),true)
BOARD_KERNEL_CMDLINE += androidboot.selinux=permissive
endif

# The vendor partition is built from the same sources as the system. KeyMint
# marks its keys with both patch levels, and takes neither without this one.
VENDOR_SECURITY_PATCH = $(PLATFORM_SECURITY_PATCH)

# The stock vbmeta has to be replaced with one that disables verification
BOARD_AVB_ENABLE := false

#
# Partitions. system (with system_ext and product inside) and vendor are
# logical partitions, in a "super" that spans the stock system and vendor
# partitions: its own table, at the start of the stock system partition, says
# where each is, and the tablet's partition table stays as it is. The erofs
# images are sized to their contents.
#
# Stock sizes: system 6534725632, vendor 1379926016, cache 419430400 (unused
# by AOSP: the metadata partition), userdata 245737959424 on a 256 GB tablet.
#
BOARD_FLASH_BLOCK_SIZE := 4096
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := erofs
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := erofs
TARGET_COPY_OUT_VENDOR := vendor
BOARD_USES_METADATA_PARTITION := true
TARGET_USERIMAGES_USE_F2FS := true
TARGET_USERIMAGES_USE_EXT4 := true
# Raw images, to write them with dd or TWRP's "Install Image"
TARGET_USERIMAGES_SPARSE_EROFS_DISABLED := true
TARGET_USERIMAGES_SPARSE_EXT_DISABLED := true

# The group is a little under half of super: for seamless updates, a second
# copy of both has to fit (see README.md). The build adds
# androidboot.super_partition=system to the command line (34 bytes).
#
# TARGET_USES_SUPER=false builds for the stock layout instead: system.img and
# vendor.img, each for its own partition.
TARGET_USES_SUPER ?= true
ifeq ($(TARGET_USES_SUPER),true)
BOARD_SUPER_PARTITION_METADATA_DEVICE := system
BOARD_SUPER_PARTITION_BLOCK_DEVICES := system vendor
BOARD_SUPER_PARTITION_SYSTEM_DEVICE_SIZE := 6534725632
BOARD_SUPER_PARTITION_VENDOR_DEVICE_SIZE := 1379926016
BOARD_SUPER_PARTITION_SIZE := 7914651648
BOARD_SUPER_PARTITION_GROUPS := gts6lwifi_dynamic_partitions
BOARD_GTS6LWIFI_DYNAMIC_PARTITIONS_SIZE := 3953131520
BOARD_GTS6LWIFI_DYNAMIC_PARTITIONS_PARTITION_LIST := system vendor
endif

# No slots yet (see README.md). Left unset, the build takes this for true and
# calls the logical partitions system_a and vendor_a, but the bootloader has
# no slot suffix for init to find them by.
AB_OTA_UPDATER := false

#
# Graphics
#
# Mesa from upstream's main branch, built with its own meson build
# (vendor/mesa3d/android): freedreno for OpenGL ES, turnip for Vulkan.
# local_manifests/gts6lwifi.xml puts it in vendor/mesa3d, next to AOSP's
# external/mesa3d, which has turnip but no freedreno (see README.md).
# Upstream's build needs meson 1.7 or later, mako, flex, bison and
# glslangValidator on the build machine.
#
# TARGET_BUILD_MESA=false uses the Mesa prebuilts of the Linaro vendor
# package instead (see Android.mk).
TARGET_BUILD_MESA ?= true
ifeq ($(TARGET_BUILD_MESA),true)
BOARD_MESA3D_USES_MESON_BUILD := true
BOARD_MESA3D_GALLIUM_DRIVERS := freedreno
BOARD_MESA3D_VULKAN_DRIVERS := freedreno
BOARD_MESA3D_MESON_ARGS := -Dfreedreno-kmds=msm
else
BOARD_USE_CUSTOMIZED_MESA := true
endif

#
# Wi-Fi: the WCN3998's WLAN, on the upstream ath10k_snoc driver, through
# nl80211. wpa_supplicant's driver commands are this device's
# (wifi/wpa_supplicant_8_lib): Android sets the country code through one.
# hostapd has no vendor library (it then builds its stub). With
# BOARD_WLAN_DEVICE unset, AOSP's Wi-Fi HAL links no vendor library either,
# and loads this device's (wifi/hal) instead.
#
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
# In this device's Soong namespace, so with its full path
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := //device/samsung/gts6lwifi:lib_driver_cmd_gts6lwifi
BOARD_HOSTAPD_DRIVER := NL80211
# wpa_supplicant's own init service, with its AIDL interface
WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true
# An access point (wlan1) or Wi-Fi Direct beside the station, as stock has
WIFI_HIDL_FEATURE_DUAL_INTERFACE := true
# Wi-Fi Aware beside the station, in place of Wi-Fi Direct
WIFI_HIDL_FEATURE_AWARE := true

# Bluetooth: the WCN3998 over UART (hci_qca), through the kernel's HCI user
# channel (android.hardware.bluetooth-service.default)
BOARD_HAVE_BLUETOOTH := true

# What this tablet needs of db845c's and Pixel's policies, and its own: see
# sepolicy/README.md
BOARD_SEPOLICY_DIRS += \
    device/samsung/gts6lwifi/sepolicy/dragonboard \
    device/samsung/gts6lwifi/sepolicy/minigbm_msm \
    device/samsung/gts6lwifi/sepolicy/pixel-power-libperfmgr \
    device/samsung/gts6lwifi/sepolicy/pixel-thermal \
    device/samsung/gts6lwifi/sepolicy

# The tablet's settings app (settings/) on system_ext, in a domain of its own:
# it calls the health HAL, and keeps the user's choices in system properties
# that vendor processes read
SYSTEM_EXT_PUBLIC_SEPOLICY_DIRS += device/samsung/gts6lwifi/sepolicy_system_ext/public
SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += device/samsung/gts6lwifi/sepolicy_system_ext/private
