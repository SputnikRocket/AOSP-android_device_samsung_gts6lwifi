/*
 * Copyright (C) 2016 The Android Open Source Project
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

/*
 * wpa_supplicant's driver commands, for ath10k: Cuttlefish's
 * (device/google/cuttlefish/guest/libs/wpa_supplicant_8_lib), with the
 * country code set through nl80211 (NL80211_CMD_REQ_SET_REG), as the
 * driver's set_country does. Android sets it with "COUNTRY <alpha2>"
 * (ISupplicantStaIface.setCountryCode), which fails without a library. The
 * commands for vendor drivers' private ioctls fail, as they did.
 */

#include <stddef.h>

#include <linux/if.h>
#include <linux/if_ether.h>

#include "android_drv.h"
#include "common.h"
#include "driver.h"
#include "driver_nl80211.h"
#include "linux_ioctl.h"

#define COUNTRY_CMD "COUNTRY "

int wpa_driver_nl80211_driver_cmd(void* priv, char* cmd, char* buf, size_t buf_len) {
    struct i802_bss* bss = priv;
    struct wpa_driver_nl80211_data* drv = bss->drv;
    int ret = 0;

    if (os_strncasecmp(cmd, COUNTRY_CMD, os_strlen(COUNTRY_CMD)) == 0) {
        const char* alpha2 = cmd + os_strlen(COUNTRY_CMD);

        if (os_strlen(alpha2) != 2) return -1;
        ret = wpa_driver_nl80211_ops.set_country(priv, alpha2);
        if (ret) wpa_printf(MSG_ERROR, "Cannot set the country code to %s: %d", alpha2, ret);
    } else if (os_strcasecmp(cmd, "STOP") == 0) {
        linux_set_iface_flags(drv->global->ioctl_sock, bss->ifname, 0);
        wpa_msg(drv->ctx, MSG_INFO, WPA_EVENT_DRIVER_STATE "STOPPED");
    } else if (os_strcasecmp(cmd, "START") == 0) {
        linux_set_iface_flags(drv->global->ioctl_sock, bss->ifname, 1);
        wpa_msg(drv->ctx, MSG_INFO, WPA_EVENT_DRIVER_STATE "STARTED");
    } else if (os_strcasecmp(cmd, "MACADDR") == 0) {
        u8 macaddr[ETH_ALEN] = {};

        ret = linux_get_ifhwaddr(drv->global->ioctl_sock, bss->ifname, macaddr);
        if (!ret) ret = os_snprintf(buf, buf_len, "Macaddr = " MACSTR "\n", MAC2STR(macaddr));
    } else if (os_strcasecmp(cmd, "RELOAD") == 0) {
        wpa_msg(drv->ctx, MSG_INFO, WPA_EVENT_DRIVER_STATE "HANGED");
    } else {
        /* A vendor driver's private command */
        wpa_printf(MSG_DEBUG, "Unsupported driver command: %s", cmd);
        ret = -1;
    }
    return ret;
}

int wpa_driver_set_p2p_noa(void* priv, u8 count, int start, int duration) {
    return -1;
}

int wpa_driver_get_p2p_noa(void* priv, u8* buf, size_t len) {
    return 0;
}

int wpa_driver_set_p2p_ps(void* priv, int legacy_ps, int opp_ps, int ctwindow) {
    return -1;
}

int wpa_driver_set_ap_wps_p2p_ie(void* priv, const struct wpabuf* beacon,
                                 const struct wpabuf* proberesp,
                                 const struct wpabuf* assocresp) {
    return 0;
}
