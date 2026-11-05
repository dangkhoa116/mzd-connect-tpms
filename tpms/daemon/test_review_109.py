"""Regressions for REVIEW-1.0.9 (5 Nov 2026), THACO side: a frame with no
reading in it (the box's "no sensor yet" status, battery, limits) must not
make old pressures look new, and decoder.py must take every frame of a
notification as tpmsd.lua does. Synthetic inputs, except the real capture
under testdata/, replayed to show the path the car ran is unchanged."""
import os
import re
import sys
from test_tpmsd import run_lua

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))
from decoder import Decoder, checksum  # noqa: E402

checks = 0


def check(name, ok, detail=''):
    global checks
    checks += 1
    assert ok, '%s %r' % (name, detail)
    print('ok:', name)


def f9(hex8):
    """an 8-byte frame with its checksum, as an F line"""
    b = bytes.fromhex(hex8)
    return 'F ' + hex8 + '%02x' % checksum(b)


GOOD = f9('55aa001118191919')                       # 2.4 2.5 2.5 2.5
NOSENSOR = [f9('55aa0000ffffffff'), f9('55aa778800000000')]

# TH1: a box that falls back to "no sensor yet" on the same link
lines, times = [GOOD], [1]
for t in range(2, 901):
    lines += NOSENSOR
    times += [t, t]
j = run_lua(lines + ['H up 0 -50'], times=times + [900])
fl = j['tyres']['fl']
check('no-sensor frames for 900 s: the age is the reading\'s', j['age'] is not None and j['age'] >= 899, j['age'])
check('and no 0 degC shown as a reading', fl['temp'] is None and fl['p'] == 2.4, fl)

# TH3 and the other frames without a reading
for name, frame in (('limits', f9('55aa972312204b00')), ('battery', f9('55aaf9ac03030203')),
                    ('status', f9('55aa000000000000'))):
    j = run_lua([GOOD] + [frame] * 3 + ['H up 0 -50'], times=[1, 300, 500, 700, 700])
    check('%s frames alone for 700 s do not freshen the data' % name, j['age'] >= 699, j['age'])
j = run_lua([GOOD, f9('55aa77881e1f1d1e'), 'H up 0 -50'], times=[1, 700, 700])
check('a temperature reading does', j['age'] == 0 and j['tyres']['fl']['temp'] == 30, j['age'])
j = run_lua([GOOD, f9('55aa141118191919'), 'H up 0 -50'], times=[1, 700, 700])
check('and so does a pressure one, alarm and all', j['age'] == 0 and j['tyres']['fl']['alarm'] is True
      and j['tyres']['fr']['alarm'] is False, j)
j = run_lua([GOOD, f9('55aa140018191919'), 'H up 0 -50'], times=[1, 700, 700])
check('a status frame still moves the alarms', j['tyres']['fl']['alarm'] is True and j['age'] >= 699, j)
j = run_lua(NOSENSOR + ['H up 1200 -50'], times=[1, 1, 2])
check('the box heard nothing yet: connected, no data age', j['connected'] and j['age'] is None
      and all(t['p'] is None and t['temp'] is None for t in j['tyres'].values()), j)

d = Decoder()
d.feed(bytes.fromhex(GOOD[2:]), now=1)
for t in range(2, 901):
    for ln in NOSENSOR:
        d.feed(bytes.fromhex(ln[2:]), now=t)
r = d.to_dict(now=900)
check('decoder.py: the same', r['age'] == 899 and r['tyres']['fl']['temp'] is None, r)

# P3: decoder.py takes every frame of a notification, as tpmsd.lua does
for name, hexs in (('two 9-byte frames', GOOD[2:] + f9('55aa778823222425')[2:]),
                   ('junk, then two 8-byte frames', '00ff55aa00111717161755aa77881e1f1d1e'),
                   ('a bad frame, then a good one', '55aa00111819191900' + f9('55aa778823222425')[2:])):
    d = Decoder()
    d.feed(bytes.fromhex(hexs), now=0)
    j = run_lua(['F ' + hexs, 'H up 0 -50'])
    check('decoder.py = tpmsd: ' + name, all(
        j['tyres'][k]['p'] == d.tyres[k]['p'] and j['tyres'][k]['temp'] == d.tyres[k]['temp']
        for k in ('fl', 'fr', 'rl', 'rr')), (j['tyres'], d.tyres))

# the real capture: every frame still a reading, the values as before
real = []
with open(os.path.join(HERE, 'testdata', 'real-board-20261005.txt'), encoding='utf-8', errors='replace') as f:
    for line in f:
        line = line.strip()
        if re.match(r'^F [0-9A-Fa-f]{18}$', line):
            real.append(line)
d, kinds = Decoder(), set()
for i, line in enumerate(real):
    kinds.add(d.feed(bytes.fromhex(line[2:]), now=i))
check('real capture: 634 frames, all readings', len(real) == 634 and kinds == {'pressure', 'temperature'}, kinds)
check('real capture: the last one dates the data', d.to_dict(now=len(real) - 1)['age'] == 0)
print('%d review 1.0.9 checks passed' % checks)
