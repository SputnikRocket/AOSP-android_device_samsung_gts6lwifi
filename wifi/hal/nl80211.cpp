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

#include "nl80211.h"

#include <errno.h>
#include <linux/nl80211.h>

#include <atomic>
#include <memory>

#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>

namespace {

// Room for the largest request: a packet filter's program
constexpr size_t kMaxRequestLen = 16384;

int finishHandler(nl_msg* /*msg*/, void* arg) {
    *static_cast<int*>(arg) = 0;
    return NL_SKIP;
}

int ackHandler(nl_msg* /*msg*/, void* arg) {
    *static_cast<int*>(arg) = 0;
    return NL_STOP;
}

int errorHandler(sockaddr_nl* /*nla*/, nlmsgerr* err, void* arg) {
    *static_cast<int*>(arg) = err->error;
    return NL_STOP;
}

// Asked for once, and on a socket of its own: on a request's, events could come
// before the answer, and get lost
int familyId() {
    static std::atomic<int> id = -1;

    if (id < 0) {
        std::unique_ptr<nl_sock, decltype(&nl_socket_free)> sock(nl_socket_alloc(), nl_socket_free);

        if (sock && !genl_connect(sock.get()))
            id = genl_ctrl_resolve(sock.get(), NL80211_GENL_NAME);
    }
    return id;
}

}  // namespace

int nl80211Request(uint8_t cmd, int flags, const std::function<int(nl_msg*)>& fill,
                   nl_recvmsg_msg_cb_t valid, void* arg) {
    std::unique_ptr<nl_sock, decltype(&nl_socket_free)> sock(nl_socket_alloc(), nl_socket_free);

    if (!sock) return -ENOMEM;
    if (genl_connect(sock.get())) return -ENOLINK;

    return nl80211Request(sock.get(), cmd, flags, fill, valid, arg);
}

int nl80211Request(nl_sock* sock, uint8_t cmd, int flags, const std::function<int(nl_msg*)>& fill,
                   nl_recvmsg_msg_cb_t valid, void* arg) {
    std::unique_ptr<nl_cb, decltype(&nl_cb_put)> own(nl_socket_get_cb(sock), nl_cb_put);
    std::unique_ptr<nl_cb, decltype(&nl_cb_put)> cb(nl_cb_clone(own.get()), nl_cb_put);
    std::unique_ptr<nl_msg, decltype(&nlmsg_free)> msg(nlmsg_alloc_size(kMaxRequestLen), nlmsg_free);
    int err = 1;

    if (!msg || !cb) return -ENOMEM;

    const int family = familyId();
    if (family < 0) return -ENOENT;

    if (!genlmsg_put(msg.get(), NL_AUTO_PORT, NL_AUTO_SEQ, family, 0, flags, cmd, 0))
        return -ENOBUFS;
    if (fill && fill(msg.get()) < 0) return -EMSGSIZE;

    nl_cb_err(cb.get(), NL_CB_CUSTOM, errorHandler, &err);
    nl_cb_set(cb.get(), NL_CB_FINISH, NL_CB_CUSTOM, finishHandler, &err);
    nl_cb_set(cb.get(), NL_CB_ACK, NL_CB_CUSTOM, ackHandler, &err);
    if (valid) nl_cb_set(cb.get(), NL_CB_VALID, NL_CB_CUSTOM, valid, arg);

    if (nl_send_auto(sock, msg.get()) < 0) return -EIO;
    while (err > 0) {
        if (nl_recvmsgs(sock, cb.get()) < 0 && err > 0) return -EIO;
    }

    return err;
}

wifi_error errnoToWifiError(int err) {
    switch (err) {
        case 0:
            return WIFI_SUCCESS;
        case -EINVAL:
        case -ERANGE:
            return WIFI_ERROR_INVALID_ARGS;
        case -EOPNOTSUPP:
            return WIFI_ERROR_NOT_SUPPORTED;
        case -ENODEV:
        case -ENETDOWN:
            return WIFI_ERROR_NOT_AVAILABLE;
        case -EBUSY:
        case -EAGAIN:
            return WIFI_ERROR_BUSY;
        case -ETIMEDOUT:
            return WIFI_ERROR_TIMED_OUT;
        case -ENOMEM:
            return WIFI_ERROR_OUT_OF_MEMORY;
        default:
            return WIFI_ERROR_UNKNOWN;
    }
}
