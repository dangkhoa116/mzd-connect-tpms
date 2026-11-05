"""VIETMAP BT10 sensor tests, from the Malide TPMS SDK in the VIETMAP Live APK.

Synthetic advertising only: no real BT10 capture yet (VIETMAP.md).
"""
import os
import sys
import tempfile
from test_tpmsd import run_lua

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..'))
import decoder  # noqa: E402

UUID = '858c8986eb1041b2b39e81bf7734b6eb'
ADDR = 'c1c2c3c4c5c6'
checks = 0


def check(name, ok, info=''):
    global checks
    checks += 1
    assert ok, name + (' ' + str(info) if info else '')
    print('ok:', name)


def ad(kpa25=92, temp_byte=0xC6, major=0x1A2B, uuid=UUID, company='4c00', prefix='0215', tx='c5'):
    """flags + manufacturer data: company, 02 15, UUID, major, minor, tx."""
    body = company + prefix + uuid + '%04x' % major + '%02x%02x' % (kpa25, temp_byte) + tx
    return '020106' + '%02x' % (len(body) // 2 + 1) + 'ff' + body


def near(lines):
    j = run_lua(lines)
    return {n['id']: n for n in j.get('near', [])}, j


a = ad()
check('the v3 test vector', a == '0201061aff4c000215' + UUID + '1a2b5cc6c5')
n, _ = near(['A %s -70 %s' % (ADDR, a)])
e = n[ADDR]
check('brand, 92 x 2.5 kPa = 2.3 bar, (0x46) - 40 = 30 C', e['brand'] == 'VIETMAP' and e['p'] == 2.3 and e['temp'] == 30, e)
check('no alarm or battery invented', e['alarm'] is False and e['batt'] is None, e)
n, _ = near(['A %s -70 %s' % (ADDR, ad(temp_byte=0x46))])
check('id bit 7 does not change the temperature', n[ADDR]['temp'] == 30)
n, _ = near(['A %s -70 %s' % (ADDR, ad(temp_byte=0xFF))])
check('7F = no temperature', n[ADDR]['temp'] is None and n[ADDR]['p'] == 2.3, n[ADDR])
n, _ = near(['A %s -70 %s' % (ADDR, ad(temp_byte=0x28))])
check('0 C', n[ADDR]['temp'] == 0)
n, _ = near(['A %s -70 %s' % (ADDR, ad(kpa25=0))])
check('0 kPa reads 0', n[ADDR]['p'] == 0)
n, _ = near(['A %s -70 %s' % (ADDR, ad(company='5900'))])
check('any company number, as the APK', n[ADDR]['brand'] == 'VIETMAP')

for name, kw in (('another UUID', {'uuid': UUID[:-2] + 'ec'}), ('not an iBeacon', {'prefix': '0216'}),
                 ('short', {'tx': ''})):
    n, _ = near(['A %s -70 %s' % (ADDR, ad(**kw))])
    check(name + ' is not VIETMAP', ADDR not in n or n[ADDR]['brand'] != 'VIETMAP', n.get(ADDR))

with tempfile.TemporaryDirectory() as d:
    s = os.path.join(d, 'sensors')
    with open(s, 'w') as out:
        out.write('fl %s fr - rl - rr -\n' % ADDR)
    j = run_lua(['A %s -70 %s' % (ADDR, a)], sensors_file=s)
    check('a learned VIETMAP sensor drives its wheel', j['src'] == 'sensors' and j['tyres']['fl']['p'] == 2.3
          and j['tyres']['fl']['temp'] == 30 and j['connected'], j['tyres']['fl'])

for kw in ({}, {'temp_byte': 0xFF}, {'kpa25': 255, 'temp_byte': 0x7E}, {'company': '0000'}):
    v = ad(**kw)
    brand, r = decoder.decode_adv(bytes.fromhex(v))
    n, _ = near(['A %s -70 %s' % (ADDR, v)])
    check('decoder.py == tpmsd.lua %s' % kw, brand == 'VIETMAP' and (r['p'], r['temp']) == (n[ADDR]['p'], n[ADDR]['temp']),
          (r, n[ADDR]))
check('decoder.py: another UUID unknown', decoder.decode_adv(bytes.fromhex(ad(uuid='00' * 16)))[0] == '?')

print('%d VIETMAP checks passed' % checks)
