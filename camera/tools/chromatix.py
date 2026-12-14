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

def ver(v):
    return '%d.%d.%d' % (v & 0xffff, (v >> 16) & 0xffff, (v >> 32) & 0xffff)

def f32(u):
    return struct.unpack('<f', struct.pack('<I', u & 0xffffffff))[0]

def dump(c, s, depth=0, maxdepth=6, limit=400, out=None):
    """Dump a symbol's slots, following (count, symbol id) references."""
    import math
    out = out if out is not None else []
    sl = c.slots(s)
    pad = '  ' * depth
    out.append('%s[%s id %d, %d slots]' % (pad, s.name, s.id, len(sl)))
    i = 0
    while i < len(sl) and len(out) < limit:
        v = sl[i]
        nxt = sl[i + 1] if i + 1 < len(sl) else None
        if nxt is not None and v < 100000 and nxt in c.syms and v > 0 and c.syms[nxt].group == 0xffffffff and depth < maxdepth:
            t = c.syms[nxt]
            out.append('%s%3d: list/str count %d -> %s' % (pad, i, v, t.name))
            if t.name.startswith('revision') or (t.size == v + 1 or t.size <= 64 and all(32 <= x < 127 or x == 0 for x in c.raw(t))):
                out.append('%s     "%s"' % (pad, c.raw(t).split(b'\0')[0].decode('latin-1')))
            else:
                dump(c, t, depth + 1, maxdepth, limit, out)
            i += 2
            continue
        fv = f32(v)
        lo = v & 0xffffffff
        hi = v >> 32
        desc = '%d' % lo if lo < 0x10000 or lo > 0xffff0000 else '%#x' % lo
        if 1e-6 < abs(fv) < 1e7 and not (lo < 0x10000):
            desc = '%g' % fv
        if hi:
            desc += ' (hi %#x: f %g %g)' % (hi, fv, f32(hi))
        out.append('%s%3d: %s' % (pad, i, desc))
        i += 1
    return out

def tree(c, s, depth=0, out=None, maxlines=200):
    """Structure only: per symbol, its slot count and the list references."""
    out = out if out is not None else []
    sl = c.slots(s)
    refs = []
    i = 0
    while i < len(sl) - 1:
        if 0 < sl[i] < 100000 and sl[i + 1] in c.syms and c.syms[sl[i + 1]].group == 0xffffffff:
            refs.append((i, sl[i], c.syms[sl[i + 1]]))
            i += 2
        else:
            i += 1
    if len(out) < maxlines:
        out.append('%s%s id %d: %d slots, refs at %s' % ('  ' * depth, s.name, s.id, len(sl), [r[0] for r in refs]))
    seen = set()
    for _, n, t in refs:
        if t.name in seen or t.name == 'revision':
            continue
        seen.add(t.name)
        tree(c, t, depth + 1, out, maxlines)
    return out

def floats(c, s, start_slot, n):
    d = c.raw(s)
    return list(struct.unpack_from('<%df' % n, d, start_slot * 8))

def ints(c, s, start_slot, n):
    d = c.raw(s)
    return list(struct.unpack_from('<%di' % n, d, start_slot * 8))
