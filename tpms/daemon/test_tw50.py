"""VIETMAP TW50 tests, from the synthetic vectors in ../TW50-vectors.json.
No real receiver capture is available."""
import json
import os
import sys
from test_tpmsd import run_lua

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from decoder import decode_tw50  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(HERE, '..', 'TW50-vectors.json'), encoding='utf-8') as f:
    VECTORS = json.load(f)
WHEEL = {'LF': 'fl', 'RF': 'fr', 'LR': 'rl', 'RR': 'rr'}

checks = 0


def check(name, ok):
    global checks
    checks += 1
    assert ok, name
    print('ok:', name)


def hx(s):
    return s.replace(' ', '').lower()


def read(lines, times=None, **kwargs):
    return run_lua(['I profile tw50'] + lines + ['H up 0 -50'],
                   times=[0] + times + [times[-1]] if times is not None else None, **kwargs)


check('the vectors file is marked synthetic', VECTORS['synthetic'] is True)
for v in VECTORS['notifications']:
    e = v['expected']
    j = read(['V ' + hx(v['hex'])])
    k = WHEEL[e['wheel']]
    t = j['tyres'][k]
    if e['kind'] == 'event':
        check(v['name'] + ': pressure in bar', t['p'] == e['pressure_bar'])
        check(v['name'] + ': temperature', t['temp'] == e['temperature_c'])
        check(v['name'] + ': low battery as the app', t['low_batt'] == e['battery_low_by_app'])
        check(v['name'] + ': warning byte not shown as an alarm', t['alarm'] is False and t['batt'] is None)
        check(v['name'] + ': only that wheel', all(j['tyres'][w]['p'] is None for w in WHEEL.values() if w != k))
        check(v['name'] + ': connected', j['connected'] and j['src'] == 'tw50' and j['experimental'])
    else:
        check(v['name'] + ': a read reply is not shown (the app logs it)', t['p'] is None and not j['connected'])

ev = {v['name']: hx(v['hex']) for v in VECTORS['notifications']}
j = read(['V ' + ev['lf_normal'], 'V ' + ev['rf_zero_c_combined_unverified'],
          'V ' + ev['lr_high_pressure'], 'V ' + ev['rr_cold_battery_alarm']])
check('four wheels', [j['tyres'][k]['p'] for k in ('fl', 'fr', 'rl', 'rr')] == [2.3, 2.2, 4.0, 2.5])
check('the receiver has no limits of its own here', j['limits'] == {'low': 1.8, 'high': 3.2, 'temp': 75})

base = bytes.fromhex(ev['lf_normal'])
j = read(['V ' + (base[:5] + b'\x00' + base[6:]).hex()])
check('battery 0 is dropped, as the app does', j['tyres']['fl']['p'] is None)
j = read(['V ' + base[:10].hex()])
check('a short message is ignored', j['tyres']['fl']['p'] is None)
for op in (0x80, 0x85):
    j = read(['V ' + (base[:1] + bytes([op]) + base[2:]).hex()])
    check('opcode %02x is not a wheel' % op, all(t['p'] is None for t in j['tyres'].values()))
j = read(['V ' + bytes.fromhex('ff ff 05 06 06 07 08 07').hex()])
check('a key-check echo is not a reading', not j['connected'])
j = read(['V ' + (base[:2] + bytes([0xa0, 0x02]) + base[4:]).hex()])
check('over 6.5 bar is invalid, not shown', j['tyres']['fl'].get('invalid') is True and j['tyres']['fl']['p'] is None)
j = read(['V ' + (base[:4] + bytes([0xd8]) + base[5:]).hex()])
check('signed temperature, no -40 offset', j['tyres']['fl']['temp'] == -40)

j = read(['V ' + ev['lf_normal'], 'H up 0 -50'], times=[0, 601])
check('old TW50 data goes stale', not j['connected'] and j['tyres']['fl']['p'] is None and j['tyres']['fl']['stale'])
j = run_lua(['V ' + ev['lf_normal'], 'H up 0 -50'])
check('a V line alone switches to TW50', j['src'] == 'tw50' and j['tyres']['fl']['p'] == 2.3)
j = run_lua(['F 55aa00111718191a', 'I profile tw50', 'V ' + ev['rr_cold_battery_alarm'], 'H up 0 -50'])
check('THACO values do not leak into TW50', j['tyres']['fl']['p'] is None and j['tyres']['rr']['p'] == 2.5)
j = run_lua(['I profile tw50', 'V ' + ev['lf_normal'], 'I profile thaco', 'F 55aa00111718191a', 'H up 0 -50'])
check('THACO works after TW50', j['tyres']['rr']['p'] == 2.6 and 'src' not in j)
j = run_lua(['I profile tw50', 'V ' + ev['lf_normal'], 'I profile icar', 'H up 0 -50'])
check('ICAR after TW50 starts empty', j['src'] == 'icar' and j['tyres']['fl']['p'] is None)
j = run_lua(['I profile tw50x', 'V ' + ev['lf_normal'], 'H up 0 -50'])
check('an unknown profile word is only logged', j['src'] == 'tw50')
# REVIEW-1.0.9 P2: the temperature byte is signed and had no lower bound
for raw, name in ((0x80, '-128 C'), (0xd7, '-41 C')):
    j = read(['V ' + (base[:4] + bytes([raw]) + base[5:]).hex()])
    check(name + ' is invalid, not shown', j['tyres']['fl'].get('invalid') is True
          and j['tyres']['fl']['temp'] is None and not j['connected'])
# REVIEW-1.0.9 P3: the warning code is kept raw, and judged by nothing yet
for code in (0x10, 0x20):
    j = read(['V ' + (base[:10] + bytes([code])).hex()])
    t = j['tyres']['fl']
    check('warning %02x kept raw, no alarm of its own' % code, t['warn'] == code and t['alarm'] is False
          and t['p'] == 2.3)
check('no warning, no warn field', 'warn' not in read(['V ' + ev['lf_normal']])['tyres']['fl'])

# decoder.py's TW50 reference and tw50_feed agree, field by field
edge = [hx(v['hex']) for v in VECTORS['notifications']]
edge += [(base[:4] + bytes([raw]) + base[5:]).hex() for raw in (0x80, 0xd7, 0xd8, 0x7d, 0x7e)]
edge += [(base[:2] + bytes([lo, hi]) + base[4:]).hex() for lo, hi in ((0x8a, 0x02), (0x8b, 0x02))]
edge += [(base[:10] + bytes([c])).hex() for c in (0x10, 0x20, 0xff)]
edge += [(base[:5] + bytes(1) + base[6:]).hex(), base[:10].hex()]
for h in edge:
    j = read(['V ' + h])
    ref = decode_tw50(bytes.fromhex(h))
    if ref is None:
        same = all(t['p'] is None and not t.get('invalid') for t in j['tyres'].values())
    else:
        k, r = ref
        t = j['tyres'][k]
        same = all(t.get(f) == r.get(f) for f in ('p', 'temp', 'low_batt', 'invalid', 'warn', 'alarm'))
    check('decoder.py agrees with tpmsd on ' + h, same)
print('%d TW50 checks passed' % checks)
