"""T611 USB receiver tests, from the com.syt.tmps 1.1 APK. No real receiver capture yet.

Runs the U-line decoding in tpmsd.lua and, when a C compiler is around (WSL),
tpms-t611's packet/frame handling with --replay. TPMS_T611_BIN may point at
an already built helper (for instance the car build under qemu-arm).
"""
import os
import shutil
import subprocess
import tempfile
from test_tpmsd import run_lua

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', 'usb', 't611.c')
checks = 0


def check(name, ok, info=''):
    global checks
    checks += 1
    assert ok, name + (' ' + str(info) if info else '')
    print('ok:', name)


def wheel(pos=0, psi10=348, temp=30, s1=0, s2=0, raw_t=None):
    """The APK's layout: "$" pos s1 s2 d hh tt "#", psi10 = d + hh * 10."""
    tt = temp + 40 if raw_t is None else raw_t
    return '$%d%X%X%d%02X%02X#' % (pos, s1, s2, psi10 % 10, psi10 // 10, tt)


f = wheel()
check('known APK-layout vector', f == '$00082246#')
j = run_lua(['U ' + f])
t = j['tyres']['fl']
check('pressure 0.1 psi -> bar, temperature -40', t['p'] == 2.4 and t['temp'] == 30, t)
check('source, connection, receiver limits default', j['src'] == 't611' and j['experimental'] and j['connected']
      and j['limits'] == {'low': 1.8, 'high': 3.2, 'temp': 75}, j)
check('no alarm, battery ok', t['alarm'] is False and t['low_batt'] is False)

j = run_lua(['U ' + wheel(i, 320 + 10 * i, 25 + i) for i in range(4)])
check('four wheels in FL FR RL RR order', [j['tyres'][k]['p'] for k in ('fl', 'fr', 'rl', 'rr')]
      == [round(v / 10 / 14.5, 2) for v in (320, 330, 340, 350)], j['tyres'])

for name, kw in (('fast leak', {'s1': 1}), ('slow leak', {'s1': 2}), ('low', {'s2': 2}),
                 ('high', {'s2': 4}), ('hot', {'s2': 8})):
    j = run_lua(['U ' + wheel(**kw)])
    check('receiver alarm: ' + name, j['tyres']['fl']['alarm'] is True)
j = run_lua(['U ' + wheel(s1=4)])
check('low battery is not an alarm', j['tyres']['fl']['low_batt'] is True and j['tyres']['fl']['alarm'] is False)
j = run_lua(['U ' + wheel(s2=0xE)])
check('hex status nibbles (the APK would choke on them)', j['tyres']['fl']['alarm'] is True and j['src'] == 't611')

j = run_lua(['U ' + wheel(raw_t=0)])
check('temperature byte 00 = no sensor', j['tyres']['fl']['p'] is None and not j.get('src'), j)
j = run_lua(['U ' + wheel(), 'U ' + wheel(raw_t=0)])
check('a wheel that goes 00 is cleared', j['tyres']['fl']['p'] is None and j['src'] == 't611')
j = run_lua(['U ' + wheel(pos=1), 'U ' + wheel(s1=8)], times=[1, 2])
check('signal lost: kept but stale', j['tyres']['fl']['p'] == 2.4 and j['tyres']['fl']['stale'] is True, j['tyres']['fl'])
j = run_lua(['U ' + wheel(s1=8)])
check('signal lost alone cannot connect', not j.get('src') and j['tyres']['fl']['p'] is None, j)
j = run_lua(['U ' + wheel(psi10=1000)])
check('out-of-range alone cannot connect', not j.get('src') and j['tyres']['fl']['p'] is None)
j = run_lua(['U ' + wheel(pos=1), 'U ' + wheel(psi10=1000)])
check('range guard', j['tyres']['fl'].get('invalid') is True and j['tyres']['fl']['p'] is None, j['tyres']['fl'])

for bad in ('$4008224 6#', '$40082246#', '$0008224#', '$00082246', '00082246#', '$0G082246#', '$000A2246#'):
    j = run_lua(['U ' + bad])
    check('malformed frame ignored ' + bad, j['tyres']['fl']['p'] is None and not j.get('src'))

j = run_lua(['U ' + f, 'U $T2E1A46#'])
check('receiver limits from $T', j['limits'] == {'high': 3.17, 'low': 1.79, 'temp': 70}, j['limits'])
j = run_lua(['U ' + f, 'U $T000000#'])
check('zero limits fall back', j['limits'] == {'low': 1.8, 'high': 3.2, 'temp': 75}, j['limits'])

j = run_lua(['U ' + f, 'U .'], times=[1, 700])
check('old T611 data gives way after 10 min', not j.get('src') and not j['connected'])
j = run_lua(['U ' + f, 'U ' + wheel(pos=1)], times=[1, 602])
check('per-wheel stale timeout', j['src'] == 't611' and j['tyres']['fl']['p'] is None and j['tyres']['fr']['p'] == 2.4)
j = run_lua(['F 55aa00111718191a', 'U ' + wheel(pos=1), 'H up 0 -50'])
check('T611 wins over a THACO box, values do not mix', j['src'] == 't611' and j['tyres']['fl']['p'] is None
      and j['tyres']['fr']['p'] == 2.4, j['tyres'])
with tempfile.TemporaryDirectory() as d:
    m = os.path.join(d, 'map')
    with open(m, 'w') as out:
        out.write('rr fr rl fl\n')
    j = run_lua(['U ' + f], map_file=m)
    check('tyre rotation applies to T611', j['tyres']['rr']['p'] == 2.4 and j['tyres']['fl']['p'] is None)


# the Python reference agrees with the daemon
import sys
sys.path.insert(0, os.path.join(HERE, '..'))
import decoder  # noqa: E402
for v in [wheel(i, 300 + 7 * i, 20 + 3 * i, s1=i, s2=2 * i) for i in range(4)]:
    w, r = decoder.decode_t611(v)
    t = run_lua(['U ' + v])['tyres'][w]
    check('decoder.py == tpmsd.lua ' + v, (r['p'], r['temp'], r['low_batt'], r['alarm'])
          == (t['p'], t['temp'], t['low_batt'], t['alarm']), (r, t))
check('decoder.py limits', decoder.decode_t611('$T2E1A46#') == ('limits', {'high': 3.17, 'low': 1.79, 'temp': 70}))
check('decoder.py rejects junk', decoder.decode_t611('$000A2246#') is None and decoder.decode_t611(wheel(raw_t=0)) == ('fl', None))

# ---------------------------------------------------------------- helper
def helper():
    b = os.environ.get('TPMS_T611_BIN')
    if b:
        return b.split()
    cc = shutil.which('gcc') or shutil.which('cc')
    if not cc:
        return None
    out = os.path.join(tempfile.mkdtemp(), 't611')
    subprocess.check_call([cc, '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-o', out, SRC])
    return [out]


def packets(data, sizes):
    """Split bytes into HID input packets [count, bytes...] padded to 32."""
    out, i = [], 0
    for n in sizes:
        chunk = data[i:i + n]
        i += n
        out.append('R ' + (bytes([len(chunk)]) + chunk).ljust(32, b'\0').hex())
    return out


exe = helper()
if exe is None:
    print('skip: no C compiler for tpms-t611')
else:
    def replay(lines):
        with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as fh:
            fh.write('\n'.join(lines) + '\n')
        try:
            r = subprocess.run(exe + ['--replay', fh.name], capture_output=True, text=True, timeout=20)
        finally:
            os.remove(fh.name)
        return r.returncode, r.stdout.splitlines(), r.stderr.splitlines()

    rc, out, err = replay([])
    check('UART set to 19200 8N1 first (APK SetConfig(8,4,1,4))', rc == 0 and err[0] == 'S ffc782d910', err)
    check('asks for readings and limits', err[1:3] == ['W 0424544f23', 'W 0424543523'], err)
    stream = (f + '$PS1#' + wheel(1) + '$T2E1A46#').encode()
    for sizes in ([31] * 2, [1] * len(stream), [5, 3, 7, 11, 2, 30]):
        rc, out, err = replay(packets(stream, sizes))
        check('frames reassembled across packets %s' % sizes[:3],
              out == ['U ' + f, 'U $PS1#', 'U ' + wheel(1), 'U $T2E1A46#'], out)
        check('heartbeat answered once', err.count('W 04245053' + '23') == 1, err)
    rc, out, err = replay(packets(b'\x00zz#$00\x0182246#$0008' + b'x' * 40 + b'#' + f.encode(), [31, 31, 31]))
    check('garbage, control bytes and over-long frames dropped', out == ['U ' + f], out)
    rc, out, err = replay(['R ff' + (b'$0008' + b'2246#').hex(), 'R 05' + b'$1008'.hex()])
    check('a lying count byte is clamped to the packet', out == ['U $00082246#'], out)
    # end to end: helper lines into the daemon
    j = run_lua(replay(packets(stream, [31, 31]))[1])
    check('helper output decodes in tpmsd', j['src'] == 't611' and j['tyres']['fr']['p'] == 2.4
          and j['limits']['temp'] == 70, j)

print('%d checks passed' % checks)
