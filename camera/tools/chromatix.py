#!/usr/bin/env python3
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

# Reader for Qualcomm CamX Chromatix parameter files (tuned/sensormodule .bin).
# Read-only; layout as documented by go-chromatix2libcamera (MIT).
import struct


class Sym:
    __slots__ = ('id', 'name', 'version', 'group', 'off', 'size')


class Chromatix:
    def __init__(self, path):
        self.buf = open(path, 'rb').read()
        b = self.buf
        assert b.startswith(b'QTI Chromatix Header')
        tab, cnt = struct.unpack_from('<II', b, 0x98)
        self.sections = {}
        for i in range(cnt):
            t, o, s = struct.unpack_from('<QQQ', b, tab + 24 * i)
            self.sections[t] = (o, s)
        so, ss = self.sections[0]
        do, ds = self.sections[1]
        self.data = b[do:do + ds]
        self.syms = {}
        self.order = []
        for p in range(so, so + ss, 0x48):
            s = Sym()
            s.id = struct.unpack_from('<Q', b, p)[0]
            s.name = b[p + 8:p + 40].split(b'\0')[0].decode('latin-1')
            s.version, s.group, s.off, s.size = struct.unpack_from('<QQQQ', b, p + 40)
            self.syms[s.id] = s
            self.order.append(s)

    def modules(self):
        return [s for s in self.order if s.group != 0xffffffff]

    def raw(self, s):
        return self.data[s.off:s.off + s.size]

    def slots(self, s):
        d = self.raw(s)
        return [struct.unpack_from('<Q', d, i)[0] for i in range(0, len(d) - 7, 8)]


def f32(u):
    return struct.unpack('<f', struct.pack('<I', u & 0xffffffff))[0]
