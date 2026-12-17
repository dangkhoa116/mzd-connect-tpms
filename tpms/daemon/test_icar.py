"""APK-derived synthetic ICAR tests. No real receiver capture is available."""
import os
import tempfile
from test_tpmsd import run_lua


def frame(wheel=1, pressure=23, temp=30, fallback=0, status=0, kind=8):
    b = [0xfc, kind, 0, wheel, status, pressure, temp, fallback, 0][:kind + 1]
    checksum = 0
    for v in b:
        checksum ^= v
    return bytes(b + [checksum]).hex()


checks = 0


def check(name, ok):
    global checks
    checks += 1
    assert ok, name
    print('ok:', name)


def read(lines, times=None, **kwargs):
    return run_lua(['I profile icar'] + lines + ['H up 0 -50'],
                   times=[0] + times + [times[-1]] if times is not None else None, **kwargs)


f = frame()
check('known APK synthetic vector', f == 'fc08000100171e0000fc')
for split in range(1, 10):
    j = read(['C ' + f[:split*2], 'C ' + f[split*2:]])
    check('notification split %d' % split, j['tyres']['fl']['p'] == 2.3 and j['tyres']['fl']['temp'] == 30)

j = read(['C ' + ''.join(frame(i, 22+i, 29+i, status=255) for i in range(1, 5))])
check('four wheels and order', [j['tyres'][k]['p'] for k in ('fl', 'fr', 'rl', 'rr')] == [2.3, 2.4, 2.5, 2.6])
check('unknown status is not battery/alarm', all(t['batt'] is None and not t['alarm'] for t in j['tyres'].values()))
check('source and connection', j['src'] == 'icar' and j['experimental'] and j['connected'])
j = read(['C ' + frame(temp=0, fallback=35)])
check('APK fallback temperature', j['tyres']['fl']['temp'] == 35)
j = read(['C ' + frame(temp=255)])
check('unverified unsigned 255 is outside display guard', not j['connected'] and j['tyres']['fl']['temp'] is None and j['tyres']['fl']['invalid'])
for kwargs in ({'pressure':255}, {'pressure':66}, {'temp':126}):
    j = read(['C ' + frame(**kwargs)])
    check('range guard does not invent sentinel ' + str(kwargs), not j['connected'] and j['tyres']['fl']['p'] is None)
j = read(['C ' + frame(pressure=65, temp=125)])
check('display guard includes documented upper limits', j['connected'] and j['tyres']['fl']['p'] == 6.5 and j['tyres']['fl']['temp'] == 125)
j = read(['C ' + frame(temp=0, fallback=0)])
check('zero degrees remains valid when APK fallback is also zero', j['tyres']['fl']['temp'] == 0)
j = read(['C ' + frame(), 'C ' + frame(temp=255)], times=[1,602])
check('out-of-range update cannot refresh old reading', not j['connected'] and j['tyres']['fl']['invalid'])

for bad in (f[:-2]+'00', frame(wheel=0), frame(wheel=5), frame(kind=7), frame(kind=4), frame(kind=2)):
    j = read(['C ' + bad])
    check('invalid data/ID/ACK cannot create readings ' + bad, not j['connected'] and j['tyres']['fl']['p'] is None)
j = read(['C 00fffcff' + f[:-2]+'00' + f])
check('resync after garbage, bad length and XOR', j['tyres']['fl']['p'] == 2.3)
j = read(['C ' + f[:8], 'H connect 0 -50', 'C ' + f[8:]])
check('partial frame cleared on disconnect', not j['connected'])
j = read(['C ' + f[:8], 'I profile icar', 'C ' + f[8:]])
check('partial frame cleared on reconnect profile', not j['connected'])
j = read(['C ' + f, 'I profile icar'])
check('reconnect cannot show old wheels as live', not j['connected'] and j['tyres']['fl']['p'] is None)
j = read(['C ' + f, 'H up 0 -50'], times=[1, 602])
check('heartbeat alone cannot freshen old ICAR data', not j['connected'] and j['tyres']['fl']['p'] is None)
j = read(['C ' + f, 'C ' + frame(wheel=2)], times=[1, 602])
check('per-wheel stale timeout', j['connected'] and j['tyres']['fl']['p'] is None and j['tyres']['fr']['p'] == 2.3)
j = read(['C ' + f, 'C ' + f[:-2]+'00'], times=[1, 602])
check('bad checksum cannot freshen data', not j['connected'])
j = run_lua(['F 55aa00111718191a', 'I profile icar', 'C ' + frame(wheel=2), 'H up 0 -50'])
check('THACO values do not leak into ICAR', j['tyres']['fl']['p'] is None and j['tyres']['fr']['p'] == 2.3)
j = run_lua(['I profile icar', 'C ' + f, 'I profile thaco', 'F 55aa00111718191a', 'H up 0 -50'])
check('THACO works after ICAR', j['tyres']['rr']['p'] == 2.6 and 'src' not in j)
with tempfile.TemporaryDirectory() as d:
    m = os.path.join(d, 'map')
    with open(m, 'w') as out:
        out.write('rr fr rl fl\n')
    j = read(['C ' + f], map_file=m)
    check('existing tyre rotation applies to ICAR', j['tyres']['rr']['p'] == 2.3 and j['tyres']['fl']['p'] is None)
fc09 = 'fc09000100015c1e0000b7'
for i in range(2,22,2):
    j = read(['C '+fc09[:i], 'C '+fc09[i:]])
    check('FC09 split %d BE16/145' % (i//2), j['tyres']['fl']['p']==2.4 and j['tyres']['fl']['temp']==30)
j = read(['C '+fc09[:-2]+'b6'])
check('bad FC09 checksum', not j['connected'])
j = read(['C '+frame(status=4)])
check('FC08 low battery is not a percentage', j['tyres']['fl']['low_batt'] and j['tyres']['fl']['batt'] is None)
j = read(['C '+f+frame(status=3)])
check('FC08 fault revokes the wheel', j['tyres']['fl']['fault'] and j['tyres']['fl']['invalid']
      and not j['connected'] and j['tyres']['fl']['p'] is None)
for status in (3,4):
    raw = bytearray.fromhex(fc09)
    raw[4],raw[7],raw[8]=status,0,24
    raw[-1] ^= status ^ 30 ^ 24
    j = read(['C '+f+raw.hex()])
    check('FC09 exact status and no temperature fallback', j['connected'] and
          j['tyres']['fl']['temp']==0 and j['tyres']['fl']['low_batt']==(status==4))
print('%d ICAR checks passed' % checks)
