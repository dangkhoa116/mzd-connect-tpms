"""Synthetic discovery/cache regressions; no claim of real receiver capture."""
import os
import tempfile
from test_tpmsd import run_lua, decode_adv

checks = 0
def check(name, ok):
    global checks
    checks += 1
    assert ok, name
    print('ok:', name)

base = bytes.fromhex('fb349b5f8000008000100000a5270000')
mfr = bytes.fromhex('08ff281d130105a376')
adv = bytes([17, 7]) + base + mfr
brand, ref = decode_adv(adv)
check('BR Bluetooth base UUID decode', brand == 'BR' and ref['p'] == 0.8)
j = run_lua(['A 112233445566 -60 ' + adv.hex()])
check('BR 128-bit service reaches Lua', j['near'][0]['brand'] == 'BR' and j['near'][0]['p'] == ref['p'])
for i in (0, 11, 14):
    bad = bytearray(base)
    bad[i] ^= 1
    data = bytes([17, 7]) + bad + mfr
    check('reject unrelated UUID byte %d' % i, decode_adv(data)[0] == '?')
    j = run_lua(['A 112233445566 -60 ' + data.hex()])
    check('Lua rejects unrelated UUID byte %d' % i, j['near'][0]['brand'] == '?')

def mai_line(address):
    m = bytes.fromhex('3412') + bytes.fromhex(address)[::-1] + bytes.fromhex('171e0000181f0001192000021a210003')
    return 'B %s -60 %s' % (address, (bytes([len(m)+1, 255])+m).hex())

with tempfile.TemporaryDirectory() as d:
    sf = os.path.join(d, 'sensors')
    selected = 'a1b2c3d4e5f6'
    with open(sf, 'w') as f:
        f.write('70mai ' + selected + '\n')
    lines = [mai_line(selected)] + [mai_line('%012x' % i) for i in range(1, 35)]
    j = run_lua(lines, sensors_file=sf, times=list(range(len(lines))))
    check('selected 70mai survives crowded cache', j['connected'] and j['tyres']['fl']['p'] == 2.3)
    check('receiver cache remains bounded', len(j['receivers']) == 16)
    j = run_lua(lines, sensors_file=sf, times=[0] + list(range(602, 602+len(lines)-1)))
    check('crowd cannot refresh selected receiver', not j['connected'] and j['tyres']['fl']['p'] == 2.3)
    with open(sf, 'w') as f:
        f.write('fl 112233445566 fr - rl - rr -\n')
    lines = ['A 112233445566 -60 ' + adv.hex()]
    lines += ['A %012x -70 %s' % (i, adv.hex()) for i in range(1, 35)]
    j = run_lua(lines, sensors_file=sf, times=list(range(len(lines))))
    check('selected individual sensor survives crowded cache', j['connected'] and j['tyres']['fl']['p'] == 0.8)
    check('sensor cache remains bounded', len(j['near']) == 16)
print('%d discovery/cache checks passed' % checks)
