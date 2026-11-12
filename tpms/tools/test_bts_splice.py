#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
"""Tests for bts-splice.py.

Runs on synthetic scripts, so it needs no firmware and is safe to run
anywhere.  If the real files happen to be beside it, it checks those too.

    python tpms/tools/test_bts_splice.py
    python tpms/tools/test_bts_splice.py --real <dir with the two .bts files>

The point of the synthetic cases: a malformed spliced script is not a failed
experiment, it is a drive with no Bluetooth, because bds pushes these records
into the radio at start-up before anything else works.
"""
import importlib.util
import os
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location(
    'btssplice', os.path.join(HERE, 'bts-splice.py'))
bs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bs)

checks = fails = 0


def ck(ok, what):
    global checks, fails
    checks += 1
    if not ok:
        fails += 1
    print('%s   %s' % ('ok  ' if ok else '!!  ', what))


# ------------------------------------------------------------ builders

def rec(t, payload):
    return struct.pack('<HH', t, len(payload)) + payload


def cmd(opcode, params=b''):
    body = bytes([0x01, opcode & 0xff, opcode >> 8, len(params)]) + params
    return rec(bs.SEND, body)


def wait():
    return rec(bs.WAIT, b'\x00' * 8)


def remark(text):
    return rec(bs.REMARK, text.encode() + b'\x00')


def patch(addr, nbytes):
    return cmd(0xff05, struct.pack('<I', addr) + b'\xaa' * nbytes)


def build(path, records):
    with open(path, 'wb') as f:
        f.write(b'BTSB' + struct.pack('<I', 1) + b'\x00' * 24)
        for r in records:
            f.write(r)
    return path


def car_script(tmp, name='car.bts'):
    """A stand-in for Mazda's: patches low memory, nothing at 0x1b0000."""
    r = [remark('# Quattro L ROM Initialization Script with automotive Support')]
    for a in (0x180000, 0x180100, 0x193200):
        r += [patch(a, 200), wait()]
    r += [cmd(0xfd80, b'\x00\x01\x00\x00\x00\x01'), wait()]
    r += [cmd(0xfd80, b'\x3c\xf0\x5f\x00\x00\x00'), wait()]
    r += [remark(''), cmd(0xfe38), wait(), remark('# END JCI/Visteon')]
    return build(os.path.join(tmp, name), r)


def donor_script(tmp, block_rec_size=200, name='donor.bts'):
    """A stand-in for TI's: the same base, plus the BLE FW block."""
    r = [remark('# Quattro L ROM Initialization Script')]
    for a in (0x180000, 0x180100, 0x193200):
        r += [patch(a, 200), wait()]
    r += [cmd(0xfd80, b'\x00\x01\x00\x00\x00\x01'), wait()]
    r += [cmd(0xfd80, b'\x3c\xf0\x5f\x00\x00\x00'), wait()]
    r += [remark('#----'),
          remark('# Description:   BLE FW Initialization Script'),
          remark('# Compatibility: BL6450L, WL127x , WL128x, NL5500L'),
          remark('#LE Enable'),
          cmd(0xfd5b, b'\x01\x01'), wait(),
          remark('# Disable Cortex Sleep'),
          cmd(0xfda8, b'\x01'), wait(),
          cmd(0xfd09, b'\x00\xc0\x1b\x00\x01\x00\x01\x00'), wait(),
          remark('# Patch Start')]
    for a in (0x1b00bc, 0x1b1000, 0x1b7000):
        r += [patch(a, block_rec_size), wait()]
    r += [remark('# Patch End'),
          cmd(0xfd09, b'\x00\xc0\x1b\x00\x00\x00\x01\x00'), wait(),
          cmd(0xfda8, b'\x00'), wait(),
          remark('#RESET BLE'),
          cmd(0xfd5b, b'\x01\x00'), wait()]
    r += [cmd(0xfddd, b'\x01'), wait(), cmd(0xfe38), wait()]
    return build(os.path.join(tmp, name), r)


# ---------------------------------------------------------------- tests

def main():
    tmp = tempfile.mkdtemp(prefix='btstest-')
    car = car_script(tmp)
    donor = donor_script(tmp)
    out = os.path.join(tmp, 'spliced.bts')

    _, cacts = bs.parse(car)
    _, dacts = bs.parse(donor)

    s, e = bs.ble_span(dacts)
    ck(dacts[s][0] == bs.REMARK and 'BLE FW' in bs.text(dacts[s][1]),
       'the BLE block is found by its own description')
    last = dacts[e]
    ck(last[0] == bs.WAIT or bs.opcode(last[1]) == 0xfd5b,
       'the block ends at RESET BLE and its wait')

    at = bs.splice_point(cacts)
    ck(bs.opcode(cacts[at - 2][1]) == 0xfd80,
       'the splice lands after the last 0xFD80, as in TI\'s own script')

    sys.argv = ['x', car, donor, out]
    bs.main()
    ck(os.path.exists(out), 'the spliced script is written')

    _, sacts = bs.parse(out)
    ck(len(sacts) == len(cacts) + (e - s + 1),
       'every record of the car\'s script survives, plus the block')

    # the car's own patches must all still be there, byte for byte
    cw = [r for t, r in cacts if t == bs.SEND and bs.opcode(r) == 0xff05]
    sw = [r for t, r in sacts if t == bs.SEND and bs.opcode(r) == 0xff05]
    ck(all(r in sw for r in cw),
       'the car\'s own patch records are unchanged, byte for byte')
    ck(len(sw) == len(cw) + 3, 'exactly the block\'s patch writes were added')

    ck(bs.check(out, car) == 0, 'the spliced script passes a strict check')

    # --- the refusals ---
    clash = os.path.join(tmp, 'clash.bts')
    r = [remark('# Description:   BLE FW Initialization Script'),
         cmd(0xfd5b, b'\x01\x01'), wait(),
         patch(0x180000, 8), wait(),            # collides with the car's
         cmd(0xfd5b, b'\x01\x00'), wait()]
    build(clash, r)
    sys.argv = ['x', car, clash, os.path.join(tmp, 'no.bts')]
    try:
        bs.main()
        ck(False, 'a colliding block is refused')
    except SystemExit as ex:
        ck('overlap' in str(ex), 'a colliding block is refused, not written')

    noble = build(os.path.join(tmp, 'noble.bts'), [remark('# nothing here')])
    sys.argv = ['x', car, noble, os.path.join(tmp, 'no2.bts')]
    try:
        bs.main()
        ck(False, 'a donor with no BLE block is refused')
    except SystemExit as ex:
        ck('no BLE add-on' in str(ex), 'a donor with no BLE block is refused')

    # --- the strict check catches real breakage ---
    torn = os.path.join(tmp, 'torn.bts')
    data = open(out, 'rb').read()
    open(torn, 'wb').write(data[:-7])
    try:
        ck(bs.check(torn) == 1, 'a truncated script fails the check')
    except SystemExit:
        ck(True, 'a truncated script fails the check')

    lying = build(os.path.join(tmp, 'lying.bts'),
                  [rec(bs.SEND, bytes([0x01, 0x05, 0xff, 0x40]) + b'\xaa' * 4),
                   wait()])
    ck(bs.check(lying) == 1,
       'a command whose length byte disagrees with its payload fails')

    nowait = build(os.path.join(tmp, 'nowait.bts'), [cmd(0xfd5b, b'\x01\x01')])
    ck(bs.check(nowait) == 1, 'a command with no wait after it fails')

    notcmd = build(os.path.join(tmp, 'notcmd.bts'),
                   [rec(bs.SEND, bytes([0x04, 0x0e, 0x04, 0x01])), wait()])
    ck(bs.check(notcmd) == 1, 'a record that is not an HCI command fails')

    # --- the size argument, which is what retires the parser risk ---
    big = donor_script(tmp, block_rec_size=250, name='big.bts')
    outbig = os.path.join(tmp, 'spliced-big.bts')
    sys.argv = ['x', car, big, outbig]
    bs.main()
    ck(bs.check(outbig, car) == 1,
       'a block with a record bigger than the stock script ever sends is flagged')

    # --- the no-LE-Enable variant, the in-car fallback ---
    outn = os.path.join(tmp, 'spliced-noenable.bts')
    sys.argv = ['x', '--no-le-enable', car, donor, outn]
    bs.main()
    _, nacts = bs.parse(outn)
    ck(not any(t == bs.SEND and bs.opcode(r) == 0xfd5b for t, r in nacts),
       'the variant contains no 0xFD5B at all')
    nw = [r for t, r in nacts if t == bs.SEND and bs.opcode(r) == 0xff05]
    ck(len(nw) == len(sw),
       'the variant still carries every patch write of the full block')
    ck(bs.check(outn, car) == 0, 'the variant passes a strict check')
    ncmd = sum(1 for t, _ in nacts if t == bs.SEND)
    fcmd = sum(1 for t, _ in nacts if t == bs.WAIT)
    ck(ncmd == fcmd, 'the variant still has one wait per command')
    allowed = {0xff05, 0xfd09, 0xfda8, 0xfd80, 0xfe38, 0xfddd}
    newops = {bs.opcode(r) for t, r in nacts if t == bs.SEND} - \
             {bs.opcode(r) for t, r in cacts if t == bs.SEND}
    ck(newops <= allowed,
       'the variant adds no opcode outside the ones the car already sends')

    # --- the enable-only variant, the minimal test ---
    oute = os.path.join(tmp, 'spliced-enableonly.bts')
    sys.argv = ['x', '--enable-only', car, donor, oute]
    bs.main()
    _, eacts = bs.parse(oute)
    ew = {bs.addr(r) for t, r in eacts if t == bs.SEND and bs.opcode(r) == 0xff05}
    cwa = {bs.addr(r) for t, r in cacts if t == bs.SEND and bs.opcode(r) == 0xff05}
    ck(ew == cwa, 'enable-only writes no memory beyond the car\'s own')
    ck(sum(1 for t, r in eacts if t == bs.SEND and bs.opcode(r) == 0xfd5b) == 2,
       'enable-only keeps both 0xFD5B commands')
    ck(bs.check(oute, car) == 0, 'enable-only passes a strict check')

    # --- optionally, the real thing ---
    real = None
    if '--real' in sys.argv:
        real = sys.argv[sys.argv.index('--real') + 1]
    if real:
        c = os.path.join(real, 'TI128x_INIT.bts')
        s_ = os.path.join(real, 'TI128x-INIT-BLE.bts')
        if os.path.exists(c) and os.path.exists(s_):
            print('\n--- the real spliced script ---')
            ck(bs.check(s_, c) == 0, 'the real spliced script passes')
        else:
            print('\n(--real given but the two .bts files were not found)')

    print('\n%d checks, %d failures' % (checks, fails))
    print('RESULT: ' + ('FAIL' if fails else 'PASS'))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
