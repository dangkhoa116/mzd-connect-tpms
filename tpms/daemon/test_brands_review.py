"""Regressions for REVIEW-BRANDS-1.0.8 (5 Nov 2026): 70mai leak/fault, THACO
data age and checksum, TP630 display guard, BR voltage. Synthetic inputs,
except the THACO box and 70mai T01 captures under testdata/ and fixtures/."""
import json
import os
import re
import sys
import tempfile
from test_tpmsd import run_lua

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))
from decoder import Decoder, decode_adv, decode_70mai  # noqa: E402

checks = 0


def check(name, ok, detail=''):
    global checks
    checks += 1
    assert ok, '%s %r' % (name, detail)
    print('ok:', name)


def selected(text):
    d = tempfile.mkdtemp()
    sf = os.path.join(d, 'sensors')
    with open(sf, 'w', newline='\n') as f:
        f.write(text + '\n')
    return sf


# ---------------------------------------------------- 70mai leak and fault
def mai(address, records):
    m = bytes.fromhex('5900') + bytes.fromhex(address)[::-1] + bytes(records)
    return bytes([len(m) + 1, 0xff]) + m


ADDR = '112233445566'
sf = selected('70mai ' + ADDR)
ok = [0x17, 0x1e, 0, 0]
data = mai(ADDR, [0x17, 0x1e, 0, 0x80] + ok * 3)
check('the review vector', data.hex() == '19ff5900665544332211171e0080171e0000171e0000171e0000')
j = run_lua(['B %s -60 %s' % (ADDR, data.hex())], sensors_file=sf)
fl = j['tyres']['fl']
check('70mai leak at a normal pressure is kept', fl['p'] == 2.3 and fl['leak'] is True
      and fl['fault'] is False and fl['alarm'] is True, fl)
check('70mai other wheels: no leak', j['tyres']['fr']['leak'] is False, j['tyres']['fr'])
check('70mai leak matches decoder.py', j['tyres'] == decode_70mai(data, ADDR), j['tyres'])
data = mai(ADDR, ok + [0x17, 0x1e, 0x02, 0] + ok * 2)
j = run_lua(['B %s -60 %s' % (ADDR, data.hex())], sensors_file=sf)
check('70mai fault kept', j['tyres']['fr']['fault'] is True and j['tyres']['fr']['leak'] is False)
data = mai(ADDR, [0x17, 0x1e, 0x08, 0x80] + ok * 3)
j = run_lua(['B %s -60 %s' % (ADDR, data.hex())], sensors_file=sf)
check('70mai: no leak on an invalid record', j['tyres']['fl']['leak'] is False and j['tyres']['fl']['p'] is None)

with open(os.path.join(HERE, '..', 'fixtures', '70mai-t01-real-2026-10-27.json'), encoding='utf-8') as f:
    T01 = json.load(f)
addr = T01['address'].replace(':', '').lower()
j = run_lua(['B %s %d %s' % (addr, T01['rssi'], T01['manufacturer_ad_hex'])], sensors_file=selected('70mai ' + addr))
want = T01['decoded_by_current_reference']
check('70mai T01 capture decodes as recorded', j['connected'] and all(
    j['tyres'][k]['p'] == want[k]['p'] and j['tyres'][k]['temp'] == want[k]['temp'] for k in want), j['tyres'])
check('70mai T01 capture: no leak, fault or alarm', not any(
    t['leak'] or t['fault'] or t['alarm'] for t in j['tyres'].values()), j['tyres'])
check('70mai T01 capture matches decoder.py',
      j['tyres'] == decode_70mai(bytes.fromhex(T01['manufacturer_ad_hex']), addr))

# ---------------------------------------------------- THACO data age
GOOD = 'F 55aa001118191919a0'                       # 2.4 2.5 2.5 2.5, real
j = run_lua([GOOD, 'F deadbeef', 'H up 0 -50'], times=[1, 602, 602])
check('an undecodable notification does not freshen old data', j['age'] is not None and j['age'] >= 600, j['age'])
j = run_lua([GOOD, 'F deadbeef', 'H up 0 -50', GOOD, 'H up 0 -50'], times=[1, 602, 602, 603, 603])
check('a decoded frame does', j['age'] == 0 and j['tyres']['fl']['p'] == 2.4, j['age'])
j = run_lua([GOOD, 'H up 300 -50'], times=[1, 1])
check('the heartbeat age still counts when it is the older one', j['age'] == 0.3, j['age'])

# ---------------------------------------------------- THACO checksum
def fl_p(line):
    return run_lua([line, 'H up 0 -50'])['tyres']['fl']['p']


check('a good 9-byte frame', fl_p(GOOD) == 2.4)
check('a bad checksum is dropped', fl_p('F 55aa00111819191900') is None)
check('25.4 bar with a bad checksum is dropped', fl_p('F 55aa0011fe19191900') is None)
check('8 bytes alone (old fixtures) still taken', fl_p('F 55aa001118191919') == 2.4)
j = run_lua(['F 55aa001118191919a0' + '55aa778823222425' + '86', 'H up 0 -50'])
check('two 9-byte frames in one notification', j['tyres']['fl']['p'] == 2.4 and j['tyres']['fl']['temp'] == 35)
j = run_lua(['F 55aa001118191919' + '55aa778823222425', 'H up 0 -50'])
check('two 8-byte frames in one notification', j['tyres']['fl']['p'] == 2.4 and j['tyres']['fl']['temp'] == 35)
j = run_lua(['F 55aa00111819191900' + '55aa778823222425' + '86', 'H up 0 -50'])
check('a bad frame does not hide the good one after it', j['tyres']['fl']['p'] is None
      and j['tyres']['fl']['temp'] == 35)
d = Decoder()
check('decoder.py: good, bad, 8-byte', d.feed(bytes.fromhex('55aa001118191919a0'))
      and d.feed(bytes.fromhex('55aa00111819191900')) is None and d.feed(bytes.fromhex('55aa001118191919')))

real = []
with open(os.path.join(HERE, 'testdata', 'real-board-20261005.txt'), encoding='utf-8', errors='replace') as f:
    for line in f:
        line = line.strip()
        if re.match(r'^F [0-9A-Fa-f]{18}$', line):
            real.append(line)
d, n = Decoder(), 0
for line in real:
    n += d.feed(bytes.fromhex(line[2:])) is not None
check('decoder.py: every frame of the real capture passes', n == len(real) == 634, n)
j = run_lua(real + ['H up 0 -50'])
check('tpmsd: the real capture decodes as decoder.py', all(
    j['tyres'][k]['p'] == d.tyres[k]['p'] and j['tyres'][k]['temp'] == d.tyres[k]['temp']
    for k in ('fl', 'fr', 'rl', 'rr')) and j['tyres']['fl']['p'] is not None, j['tyres'])

# ---------------------------------------------------- TP630 display guard
BAD630 = '13ff000100eaca108a78ffffffffe60a0000ff00'
sf = selected('fl 80EACA108A78 fr - rl - rr -')
j = run_lua(['A 80EACA108A78 -70 ' + BAD630, 'H scan -1 0'], sensors_file=sf)
fl = j['tyres']['fl']
check('TP630 42949 bar is invalid, not shown', fl.get('invalid') is True and fl['p'] is None
      and fl['temp'] is None and fl['batt'] is None, fl)
check('TP630 invalid reading is not live', j['connected'] is False and j['age'] is None, j)
check('TP630 guard matches decoder.py', decode_adv(bytes.fromhex(BAD630)) ==
      ('TP630', {'alarm': False, 'invalid': True, 'slot': None}))
ok630 = '13ff000180eaca108a7870820300e60a0000ff00'   # 2.3 bar, 27.9 C, battery 255
j = run_lua(['A 80EACA108A78 -70 ' + ok630, 'H scan -1 0'], sensors_file=sf)
check('TP630 battery over 100 % not shown, reading kept', j['tyres']['fl']['p'] == 2.3
      and j['tyres']['fl']['batt'] is None and j['connected'], j['tyres']['fl'])
for temp, name in ((-4001, 'below -40 C'), (12501, 'over 125 C')):
    ad = bytes.fromhex(ok630)
    ad = ad[:14] + temp.to_bytes(4, 'little', signed=True) + ad[18:]
    check('TP630 ' + name + ' is invalid', decode_adv(ad)[1].get('invalid') is True and
          run_lua(['A 80EACA108A78 -70 ' + ad.hex()], sensors_file=sf)['tyres']['fl'].get('invalid') is True)

# ---------------------------------------------------- BR voltage
sf = selected('fl - fr - rl - rr 112233445566')
j = run_lua(['A 112233445566 -66 0303a52708ff281d130105a376', 'H scan -1 0'], sensors_file=sf)
check('BR voltage on the chosen wheel', j['tyres']['rr']['volt'] == 2.9 and j['tyres']['rr']['p'] == 0.8, j['tyres']['rr'])
check('no voltage where none was decoded', 'volt' not in j['tyres']['fl'])
print('%d review checks passed' % checks)
