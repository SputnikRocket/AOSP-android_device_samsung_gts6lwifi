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

# Extract stock camera tuning values (CamX Chromatix) for libcamera's software ISP.
import json
import struct
import sys

import chromatix as cx


def mod(c, name, grp):
    return [s for s in c.modules() if s.name == name and s.group == grp][0]


def items(c, ref_count, ref_id):
    """Elements of a list symbol: (symbol, element index, slot base)."""
    s = c.syms[ref_id]
    n = len(c.slots(s))
    per = n // ref_count
    return s, [(s, i * per) for i in range(ref_count)], per


def lists_in(c, s, base, per):
    """(slot, count, id) of the list references within one element."""
    sl = c.slots(s)[base:base + per]
    out = []
    i = 0
    while i < len(sl) - 1:
        if 0 < sl[i] < 100000 and sl[i + 1] in c.syms and c.syms[sl[i + 1]].group == 0xffffffff \
           and c.syms[sl[i + 1]].name != 'revision':
            out.append((i, sl[i], sl[i + 1]))
            i += 2
        else:
            i += 1
    return out


def descend(c, s, base, per, path):
    """Follow the first list reference repeatedly; path = list of element indices to pick."""
    for pick in path:
        refs = lists_in(c, s, base, per)
        _, cnt, rid = refs[0]
        s, els, per = items(c, cnt, rid)
        s, base = els[min(pick, cnt - 1)]
    return s, base, per


def packed(c, s, slotno, n, fmt='f'):
    return list(struct.unpack_from('<%d%s' % (n, fmt), c.raw(s), slotno * 8))


c = cx.Chromatix(sys.argv[1])
out = {}

# Colour correction: cc13_ipe, default tuning (IPE group 3); per AEC region, per CCT
m = mod(c, 'cc13_ipe', 3)
mn = len(c.slots(m))
s, base, per = descend(c, m, 0, mn, [0, 0, 0])      # drc gain -> hdr aec -> led idx
refs = lists_in(c, s, base, per)                    # led idx element: aec list
_, cnt, rid = refs[0]
aec_s, aec_els, aec_per = items(c, cnt, rid)
ccm = []
for (es, eb) in aec_els:
    trig4 = [c.slots(es)[eb + k] & 0xffffffff for k in range(4)]
    _, n, cid = lists_in(c, es, eb, aec_per)[0]
    cs, cels, cper = items(c, n, cid)
    region = []
    for (ts, tb) in cels:
        lo, hi = c.slots(ts)[tb] & 0xffffffff, c.slots(ts)[tb + 1] & 0xffffffff
        mat = packed(c, ts, tb + 2, 9)
        k = packed(c, ts, tb + 7, 3, 'i')
        region.append({'cct': (lo, hi), 'ccm': [round(x, 4) for x in mat], 'k': k})
    ccm.append({'aec_trigger': trig4, 'ccts': region})
out['ccm'] = ccm

# Black level: bls12_ife (IFE group 2): per AEC (gain) region
m = mod(c, 'bls12_ife', 2)
s, base, per = descend(c, m, 0, len(c.slots(m)), [0, 0, 0])
_, cnt, rid = lists_in(c, s, base, per)[0]
aec_s, aec_els, aec_per = items(c, cnt, rid)
bls = []
for (es, eb) in aec_els:
    t = [c.slots(es)[eb + k] & 0xffffffff for k in range(4)]
    _, n, cid = lists_in(c, es, eb, aec_per)[0]
    cs, cels, cper = items(c, n, cid)
    vals = [c.slots(cs)[cels[0][1] + k] & 0xffffffff for k in range(cper)]
    bls.append({'aec_trigger': t, 'cct0': vals})
out['bls'] = bls

# Gamma: gamma15_ipe (IPE group 3)
m = mod(c, 'gamma15_ipe', 3)
s, base, per = descend(c, m, 0, len(c.slots(m)), [0, 0, 0, 0, 0, 0])
refs = lists_in(c, s, base, per)
_, n, gid = refs[0]
gs, gels, gper = items(c, n, gid)
gam = []
for (ts, tb) in gels:
    ch = c.slots(ts)[tb] & 0xffffffff
    tab = packed(c, ts, tb + 1, 257)
    gam.append({'channel': ch, 'table': tab})
out['gamma'] = gam

# Lens shading: lsc34_ife (IFE group 2), first lens position / regions
m = mod(c, 'lsc34_ife', 2)
s, base, per = descend(c, m, 0, len(c.slots(m)), [0, 0, 0, 0, 0])
_, cnt, rid = lists_in(c, s, base, per)[0]
aec_s, aec_els, aec_per = items(c, cnt, rid)
lsc = []
for (es, eb) in aec_els:
    t = [c.slots(es)[eb + k] & 0xffffffff for k in range(4)]
    for (_, n, cid) in lists_in(c, es, eb, aec_per):
        cs, cels, cper = items(c, n, cid)
        for (ts, tb) in cels:
            lo, hi = c.slots(ts)[tb] & 0xffffffff, c.slots(ts)[tb + 1] & 0xffffffff
            refs2 = lists_in(c, ts, tb, cper)
            for (_, n2, aid) in refs2:
                as_, aels, aper = items(c, n2, aid)
                for (us, ub) in aels:
                    alo, ahi = c.slots(us)[ub] & 0xffffffff, c.slots(us)[ub + 1] & 0xffffffff
                    tabs = [packed(c, us, ub + 2 + 111 * k, 221) for k in range(4)]
                    lsc.append({'aec_trigger': t, 'cct': (lo, hi), 'awb': (alo, ahi),
                                'tables': tabs})
out['lsc'] = lsc

# Levels of the reference module, whose shading those tables correct
s = [s for s in c.order if s.name == 'mod_lsc34_golden_cct_data' and len(c.slots(s)) >= 446][0]
out['lsc_golden'] = [packed(c, s, 2 + 111 * k, 221) for k in range(4)]

# AWB reference points and AE target: raw slots
out['refPtV1'] = c.slots(mod(c, 'refPtV1', 5))
out['metering'] = c.slots(mod(c, 'Metering', 5))[:60]

with open(sys.argv[2], 'w') as f:
    json.dump(out, f)
print('ccm regions', len(ccm), [len(r['ccts']) for r in ccm])
for r in ccm[:1]:
    for e in r['ccts']:
        print(' ', e['cct'], e['ccm'], e['k'])
print('bls', [(b['aec_trigger'], b['cct0'][2]) for b in bls])
print('gamma channels', [(g['channel'], round(max(g['table']), 1),
                          [round(x) for x in g['table'][::32]]) for g in gam])
print('lsc entries', len(lsc), [(e['aec_trigger'], e['cct'], e['awb'],
                                 round(max(e['tables'][0]), 3)) for e in lsc[:12]])
