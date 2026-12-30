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

LOCAL_PATH := $(call my-dir)

ifeq ($(TARGET_DEVICE),gts6lwifi)

$(eval $(call declare-1p-copy-files,device/samsung/gts6lwifi,.rc))
$(eval $(call declare-1p-copy-files,device/samsung/gts6lwifi,.xml))
$(eval $(call declare-1p-copy-files,device/samsung/gts6lwifi,fstab.gts6lwifi))
$(eval $(call declare-1p-copy-files,device/samsung/gts6lwifi,fstab.gts6lwifi.static))
$(eval $(call declare-1p-copy-files,device/samsung/gts6lwifi,.conf))

# AOSP's turnip has the name of the one built here, which the build refuses
ifneq ($(wildcard external/mesa3d/src/freedreno/vulkan/Android.bp),)
ifeq ($(wildcard external/mesa3d/src/freedreno/vulkan/.find-ignore),)
$(error external/mesa3d has a vulkan.freedreno too. Update .repo/local_manifests/gts6lwifi.xml from device/samsung/gts6lwifi/local_manifests, and run repo sync device/samsung/gts6lwifi)
endif
endif

# The patches to AOSP and Mesa (patches/): one file that each patch changes,
# and what is in it then
define gts6lwifi-check-patch
$(if $(filter-out 0,$(shell grep -c "$(strip $(2))" $(1) 2>/dev/null)),,\
  $(error $(1) isn't patched: run device/samsung/gts6lwifi/patches/apply.sh))
endef
$(call gts6lwifi-check-patch,build/release/aconfig/cp4a/android.hardware.usb.flags/enable_aoa_userspace_implementation_flag_values.textproto,ENABLED)
$(call gts6lwifi-check-patch,packages/modules/Connectivity/bpf/progs/netd.c,stats. 7_3. INF. 26Q4)
$(call gts6lwifi-check-patch,packages/modules/Bluetooth/system/btif/src/btif_av.cc,IsLowLatencyCodecSet)
$(call gts6lwifi-check-patch,packages/modules/Bluetooth/system/include/hardware/bt_av.h,SOURCE_APTX_LL)
$(call gts6lwifi-check-patch,packages/modules/Bluetooth/system/stack/a2dp/a2dp_sbc.cc,kSbcDualChannelProperty)
$(call gts6lwifi-check-patch,packages/modules/Bluetooth/system/include/hardware/bt_av.h,SOURCE_SSC)
$(call gts6lwifi-check-patch,packages/modules/Bluetooth/system/include/hardware/bt_av.h,SOURCE_APTX_ADAPTIVE)
$(call gts6lwifi-check-patch,packages/modules/Bluetooth/android/app/src/com/android/bluetooth/media_audio/sink/MediaAudioServer.kt,a2dp_sink_automatically_request_audio_focus)
$(call gts6lwifi-check-patch,packages/modules/Bluetooth/system/btif/src/btif_av.cc,btif_av_is_dual_audio_enabled)
$(call gts6lwifi-check-patch,packages/apps/Camera2/src/com/android/camera/data/CameraFilmstripDataAdapter.java,FilmstripItem duplicate)
$(call gts6lwifi-check-patch,external/drm_hwcomposer/compositor/CompositionPlanner.h,LayersUseDifferentColorGamuts)
$(call gts6lwifi-check-patch,external/drm_hwcomposer/utils/properties.cpp,panel_color_mode_path)
$(call gts6lwifi-check-patch,external/drm_hwcomposer/drm/DrmDisplayPipeline.cpp,CanClone)
$(call gts6lwifi-check-patch,external/drm_hwcomposer/utils/properties.cpp,convert_layer_colors)
$(call gts6lwifi-check-patch,external/drm_hwcomposer/Android.bp,libtonemap_srcs)
$(call gts6lwifi-check-patch,external/drm_hwcomposer/utils/properties.cpp,backlight_lit_at_zero)
$(call gts6lwifi-check-patch,external/drm_hwcomposer/utils/properties.cpp,compose_cursor_with_gpu)
$(call gts6lwifi-check-patch,external/minigbm/msm.c,MSM_BO_CACHED_COHERENT)
$(call gts6lwifi-check-patch,external/minigbm/msm.c,video encoder take the 10 bit)
$(call gts6lwifi-check-patch,external/minigbm/msm.c,PROP_NV12_UBWC)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Decoder.cpp,VIDIOC_S_PARM)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Device.cpp,supportsHEVCHighTier)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Decoder.cpp,YCBCR_P010)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Encoder.cpp,mPlanes\[0\].mSize + planes)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Encoder.cpp,setColorAspects)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Encoder.cpp,configureHEVC)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Encoder.cpp,stateHLG)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Device.cpp,V4L2_PIX_FMT_MPEG2)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Decoder.cpp,DISPLAY_DELAY)
$(call gts6lwifi-check-patch,external/v4l2_codec2/v4l2/V4L2Decoder.cpp,V4L2_PIX_FMT_QC08C)
$(call gts6lwifi-check-patch,external/webrtc/Android.bp,//device/samsung/gts6lwifi/audio)
$(call gts6lwifi-check-patch,external/wpa_supplicant_8/src/ap/acs.c,acs_count_bss_on_chan)
$(call gts6lwifi-check-patch,external/wpa_supplicant_8/src/ap/hostapd.c,hostapd_set_sta_channel)
$(call gts6lwifi-check-patch,frameworks/native/opengl/libs/hooks.h,GL_EXTENSIONS 512)
$(call gts6lwifi-check-patch,frameworks/native/libs/tonemap/Android.bp,libtonemap_srcs)
$(call gts6lwifi-check-patch,vendor/mesa3d/src/freedreno/vulkan/tu_knl_drm.cc,64 \* 1024)
$(call gts6lwifi-check-patch,vendor/mesa3d/src/freedreno/vulkan/tu_image.cc,G10X6_B10X6R10X6_2PLANE_420)

# /vendor/firmware_mnt, where init mounts the firmware partition (fstab), as
# on stock: an empty directory in the vendor image, which no Soong module
# type makes. Installed with the vendor image's files, as Google's SM8150
# and SDM845 boards make theirs (device/google/coral, crosshatch).
GTS6LWIFI_FIRMWARE_MOUNT_POINT := $(TARGET_OUT_VENDOR)/firmware_mnt
ALL_DEFAULT_INSTALLED_MODULES += $(GTS6LWIFI_FIRMWARE_MOUNT_POINT)
$(GTS6LWIFI_FIRMWARE_MOUNT_POINT):
	@mkdir -p $@

# super_system.img: the table of the logical partitions, system.img and
# vendor.img, to write to the stock system partition (see BoardConfig.mk).
# AOSP's own super.img needs a stock partition named super: device.mk turns it
# off. gts6lwifi-super-nodeps makes super_system.img of the system.img and
# vendor.img that are there, a GSI for example.
ifeq ($(TARGET_USES_SUPER),true)

GTS6LWIFI_SUPER_IMAGE := $(PRODUCT_OUT)/super_system.img
GTS6LWIFI_SUPER_DIR := $(call intermediates-dir-for,PACKAGING,gts6lwifi_super)
GTS6LWIFI_SUPER_PARTS := $(PRODUCT_OUT)/system.img $(PRODUCT_OUT)/vendor.img
GTS6LWIFI_TRIM_SUPER := $(LOCAL_PATH)/trim-super.sh
GTS6LWIFI_LPDUMP := $(HOST_OUT_EXECUTABLES)/lpdump$(HOST_EXECUTABLE_SUFFIX)
GTS6LWIFI_SUPER_TOOLS := $(LPMAKE) $(BUILD_SUPER_IMAGE) $(GTS6LWIFI_LPDUMP)

# As AOSP's build-superimage-target, but for the files' names. lpmake writes
# into the directory, but doesn't make it.
define gts6lwifi-build-super
  rm -rf $(GTS6LWIFI_SUPER_DIR)/images $(GTS6LWIFI_SUPER_DIR)/misc_info.txt
  mkdir -p $(GTS6LWIFI_SUPER_DIR)/images
  $(call dump-super-image-info,$(GTS6LWIFI_SUPER_DIR)/misc_info.txt)
  $(foreach p,$(BOARD_SUPER_PARTITION_PARTITION_LIST), \
    echo "$(p)_image=$(PRODUCT_OUT)/$(p).img" >> $(GTS6LWIFI_SUPER_DIR)/misc_info.txt;)
  PATH=$(dir $(LPMAKE)):$$PATH \
    $(BUILD_SUPER_IMAGE) -v $(GTS6LWIFI_SUPER_DIR)/misc_info.txt $(GTS6LWIFI_SUPER_DIR)/images
  $(GTS6LWIFI_TRIM_SUPER) $(GTS6LWIFI_LPDUMP) $(GTS6LWIFI_SUPER_DIR)/images $(GTS6LWIFI_SUPER_IMAGE) $(GTS6LWIFI_SUPER_PARTS)
endef

$(GTS6LWIFI_SUPER_IMAGE): $(GTS6LWIFI_SUPER_PARTS) $(GTS6LWIFI_SUPER_TOOLS) $(GTS6LWIFI_TRIM_SUPER)
	$(call pretty,"Target super image: $@")
	$(call gts6lwifi-build-super)

.PHONY: gts6lwifi-super gts6lwifi-super-nodeps
gts6lwifi-super: $(GTS6LWIFI_SUPER_IMAGE)
gts6lwifi-super-nodeps: | $(GTS6LWIFI_SUPER_TOOLS)
	$(call pretty,"make $(GTS6LWIFI_SUPER_IMAGE): ignoring dependencies")
	$(call gts6lwifi-build-super)

droidcore-unbundled: $(GTS6LWIFI_SUPER_IMAGE)

endif

# With TARGET_BUILD_MESA=false (BoardConfig.mk), Mesa (freedreno and turnip)
# from the Linaro vendor package, the build that db845c ships, in place of
# upstream's from vendor/mesa3d. The package's own Android.mk only defines
# these modules for db845c and sm8x50 (by TARGET_DEVICE), so define them
# here, from the same files.
ifneq ($(TARGET_BUILD_MESA),true)

GTS6LWIFI_MESA_DIR := $(LINARO_VENDOR_PATH)shared/$(EXPECTED_LINARO_VENDOR_VERSION)/mesa_prebuilt

ifeq ($(wildcard $(GTS6LWIFI_MESA_DIR)/LICENSE),)
$(warning Missing $(GTS6LWIFI_MESA_DIR): run ./device/linaro/dragonboard/fetch-vendor-package.sh)
else

# $(1): module name, $(2): directory under lib64/ (empty for lib64/ itself),
# $(3): the libraries it links against (its DT_NEEDED, less libc, libm, libdl
# and libc++, which the build adds itself). Listing them makes the build
# install their vendor variants: nothing else on this device's vendor
# partition needs libhardware or libui, and without them SurfaceFlinger
# cannot load libEGL_mesa.
define gts6lwifi-mesa-prebuilt
include $$(CLEAR_VARS)
LOCAL_MODULE := $(1)
LOCAL_MODULE_RELATIVE_PATH := $(2)
LOCAL_LICENSE_KINDS := SPDX-license-identifier-MIT
LOCAL_LICENSE_CONDITIONS := notice
LOCAL_NOTICE_FILE := $(GTS6LWIFI_MESA_DIR)/LICENSE
LOCAL_MODULE_CLASS := SHARED_LIBRARIES
LOCAL_MODULE_SUFFIX := .so
LOCAL_VENDOR_MODULE := true
LOCAL_STRIP_MODULE := false
LOCAL_CHECK_ELF_FILES := false
LOCAL_MULTILIB := 64
LOCAL_SHARED_LIBRARIES := $(3)
LOCAL_SRC_FILES := ../../../$(GTS6LWIFI_MESA_DIR)/lib64/$(if $(2),$(2)/)$(1).so
include $$(BUILD_PREBUILT)
endef

GTS6LWIFI_MESA_GALLIUM_LIBS := libdrm liblog libcutils libz libsync
GTS6LWIFI_MESA_WINSYS_LIBS := libdrm liblog libcutils libnativewindow libsync libhardware libui

$(eval $(call gts6lwifi-mesa-prebuilt,libEGL_mesa,egl,$(GTS6LWIFI_MESA_WINSYS_LIBS) libgallium_dri))
$(eval $(call gts6lwifi-mesa-prebuilt,libGLESv1_CM_mesa,egl,libgallium_dri))
$(eval $(call gts6lwifi-mesa-prebuilt,libGLESv2_mesa,egl,libgallium_dri))
$(eval $(call gts6lwifi-mesa-prebuilt,libgallium_dri,,$(GTS6LWIFI_MESA_GALLIUM_LIBS)))
$(eval $(call gts6lwifi-mesa-prebuilt,vulkan.freedreno,hw,$(GTS6LWIFI_MESA_WINSYS_LIBS) libz))

endif
endif

endif
