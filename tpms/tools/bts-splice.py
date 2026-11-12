#!/usr/bin/env python3
# Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
"""Splice TI's BLE FW add-on into the car's own Bluetooth init script.

The car's /jci/bds/TI128x_INIT.bts (Quattro L 6.0.15 ROM, automotive service
pack TI_P6_15.113) carries no BLE firmware, which is why the controller
refuses Write LE Host Support with 0x11.  TI's public service pack for the
*same* ROM (TIInit_10.6.15.bts, TI_P6_15.93, in github.com/TI-ECS/bt-firmware)
ends with a self-contained "BLE FW Initialization Script v1.2" block that
loads the chip's BLE Cortex and whose compatibility line is
"BL6450L, WL127x, WL128x, NL5500L" - this car's part.

This copies that block, byte for byte, into the car's script at the same
position it occupies in TI's own file.  Nothing else is changed, and the
block writes only to 0x1b0000-0x1b8000, which the car's script never touches.

    python bts-splice.py TI128x_INIT.bts TIInit_10.6.15.bts out.bts
    python bts-splice.py --report <any.bts>
"""
import struct
import sys

HDR = 32
SEND, WAIT, SERIAL, DELAY, RUN, REMARK = 1, 2, 3, 4, 5, 6


def parse(path):
    b = open(path, 'rb').read()
    if b[:4] != b'BTSB':
        raise SystemExit('%s: not a BTS script' % path)
    acts, off = [], HDR
    while off + 4 <= len(b):
        t, n = struct.unpack_from('<HH', b, off)
        acts.append((t, b[off:off + 4 + n]))   # raw record, header included
        off += 4 + n
    if off != len(b):
        raise SystemExit('%s: %d trailing bytes' % (path, len(b) - off))
    return b[:HDR], acts


def opcode(raw):
    if raw[0] != SEND or len(raw) < 7:
        return None
    return struct.unpack_from('<H', raw, 5)[0]


def addr(raw):
    return struct.unpack_from('<I', raw, 8)[0] if len(raw) >= 12 else None


def text(raw):
    return raw[4:].rstrip(b'\x00').decode('latin1').strip()


def drop_le_enable(block):
    """Remove the two 0xFD5B records (and the wait after each).

    0xFD5B "LE Enable" is the only command in the block this chip has never
    been sent, and it is the FIRST one - before the download. If the ROM
    refuses it, bds's downloader is likely to abandon radio init, which
    costs the whole boot's Bluetooth.

    This variant keeps only commands the car already sends to this radio
    (0xFF05, 0xFD09, 0xFDA8), so a boot that still works tells us the
    download itself is tolerated, and a chip that still refuses LE tells us
    the download alone is not enough. Either way it is an answer, and it
    cannot be the one command that was going to be refused.
    """
    out, skip = [], False
    for t, raw in block:
        if t == SEND and opcode(raw) == 0xfd5b:
            skip = True
            continue
        if skip and t == WAIT:
            skip = False
            continue
        skip = False
        out.append((t, raw))
    return out


def enable_only(block):
    """Keep the enable sequence, drop the 67 patch writes.

    The add-on turned out to be a PATCH SET, not a firmware image: 67 small
    scattered writes, 19 of them a single 32-bit ARM instruction, into a
    window that is only 17% filled.  You patch code that is already there -
    so the BLE firmware is resident in the chip's ROM, and this car has the
    same ROM (Quattro 6.0.15) as the script TI shipped the add-on with.

    That makes a minimal test worth having: the enable sequence alone, four
    commands, no memory written at all.  If LE comes alive the ROM had it
    all along; if it comes alive and misbehaves, the 67 fixes are what the
    full variant adds.
    """
    out, skip = [], False
    for t, raw in block:
        if t == SEND and opcode(raw) == 0xff05:
            skip = True                      # and its wait with it
            continue
        if skip and t == WAIT:
            skip = False
            continue
        skip = False
        out.append((t, raw))
    return out


def ble_span(acts):
    """Records of the "BLE FW Initialization Script" block, inclusive."""
    start = end = None
    for i, (t, raw) in enumerate(acts):
        if t == REMARK and 'BLE FW Initialization' in text(raw):
            start = i
        if start is not None and t == SEND and opcode(raw) == 0xfd5b \
                and raw[8:10] == b'\x01\x00':          # the "RESET BLE" tail
            end = i
            break
    if start is None or end is None:
        raise SystemExit('no BLE add-on block found')
    while end + 1 < len(acts) and acts[end + 1][0] == WAIT:
        end += 1
    return start, end


def splice_point(acts):
    """After the last 0xFD80 pair - where TI's own script puts the block."""
    last = None
    for i, (t, raw) in enumerate(acts):
        if t == SEND and opcode(raw) == 0xfd80:
            last = i
    if last is None:
        raise SystemExit('no 0xFD80 anchor in the car script')
    while last + 1 < len(acts) and acts[last + 1][0] == WAIT:
        last += 1
    return last + 1


def check(path, against=None):
    """Validate a BTS script the way a downloader will walk it.

    A malformed script is not a failed experiment, it is a drive with no
    Bluetooth: bds sends these records to the radio one by one at start-up.
    Everything here is checkable at the desk.
    """
    bad = []
    hdr, acts = parse(path)
    if hdr[:4] != b'BTSB':
        bad.append('bad magic %r' % hdr[:4])

    cmds = waits = 0
    biggest = 0
    for i, (t, raw) in enumerate(acts):
        n = len(raw) - 4
        if t not in (SEND, WAIT, SERIAL, DELAY, RUN, REMARK):
            bad.append('record %d: unknown action type %d' % (i, t))
        if t == SEND:
            cmds += 1
            if n < 4:
                bad.append('record %d: command too short (%d bytes)' % (i, n))
                continue
            if raw[4] != 0x01:
                bad.append('record %d: not an HCI command packet (0x%02x)'
                           % (i, raw[4]))
            plen = raw[7]
            if plen != n - 4:
                bad.append('record %d: length byte %d but %d bytes of payload'
                           % (i, plen, n - 4))
            biggest = max(biggest, n)
        elif t == WAIT:
            waits += 1

    if cmds != waits:
        bad.append('%d commands but %d waits - every command needs one'
                   % (cmds, waits))

    print('%s' % path)
    print('    %d records, %d commands, %d waits' % (len(acts), cmds, waits))
    print('    largest command record: %d bytes' % biggest)

    if against:
        _, ref = parse(against)
        ref_big = max((len(r) - 4) for t, r in ref if t == SEND)
        ref_addr = {addr(r) for t, r in ref if t == SEND and opcode(r) == 0xff05}
        new_addr = {addr(r) for t, r in acts if t == SEND and opcode(r) == 0xff05}
        print('    the car\'s own script: largest %d bytes, %d patch writes'
              % (ref_big, len(ref_addr)))
        # The stock boot already pushed a record of ref_big bytes through
        # this parser, so anything no larger is proven to fit.
        if biggest > ref_big:
            bad.append('a record is BIGGER (%d) than anything the stock script '
                       'ever sends (%d) - the parser has not been proven at '
                       'that size' % (biggest, ref_big))
        else:
            print('    OK: no record is larger than one the stock boot already '
                  'sends')
        missing = ref_addr - new_addr
        if missing:
            bad.append("%d of the car's own patch writes are MISSING, e.g. %s"
                       % (len(missing), hex(sorted(missing)[0])))
        else:
            print("    OK: all %d of the car's own patch writes are still there"
                  % len(ref_addr))
        added = sorted(new_addr - ref_addr)
        if added:
            print('    added %d patch writes, %#x..%#x'
                  % (len(added), added[0], added[-1]))

    if bad:
        print('    FAILED:')
        for b in bad:
            print('      - ' + b)
        return 1
    print('    PASS')
    return 0


def report(path):
    hdr, acts = parse(path)
    cmds = [raw for t, raw in acts if t == SEND]
    writes = [(addr(r), r[7]) for r in cmds if opcode(r) == 0xff05]
    print('%s: %d records, %d commands' % (path, len(acts), len(cmds)))
    for t, raw in acts[:16]:
        s = text(raw)
        if t == REMARK and s.startswith('#') and len(s) > 3:
            print('   ', s)
    if writes:
        lo = min(a for a, _ in writes)
        hi = max(a for a, _ in writes)
        print('    0xFF05 writes: %d, %d bytes, %#x..%#x'
              % (len(writes), sum(n for _, n in writes), lo, hi))
    print('    BLE add-on: %s'
          % ('PRESENT' if any(opcode(r) == 0xfd5b for r in cmds) else 'absent'))


def main():
    if sys.argv[1:2] == ['--report']:
        for p in sys.argv[2:]:
            report(p)
        return
    if sys.argv[1:2] == ['--check']:
        rest = sys.argv[2:]
        against = None
        if '--against' in rest:
            i = rest.index('--against')
            against = rest[i + 1]
            rest = rest[:i] + rest[i + 2:]
        rc = 0
        for p in rest:
            rc |= check(p, against)
        raise SystemExit(rc)
    args = sys.argv[1:]
    variant = 'full'
    if '--no-le-enable' in args:
        args.remove('--no-le-enable')
        variant = 'noenable'
    if '--enable-only' in args:
        args.remove('--enable-only')
        variant = 'enableonly'
    car, donor, out = args[0], args[1], args[2]
    hdr, cacts = parse(car)
    _, dacts = parse(donor)

    s, e = ble_span(dacts)
    block = dacts[s:e + 1]
    if variant == 'noenable':
        before = len(block)
        block = drop_le_enable(block)
        print('variant: no LE Enable (dropped %d records; every command left '
              'is one this car already sends)' % (before - len(block)))
    elif variant == 'enableonly':
        before = len(block)
        block = enable_only(block)
        print('variant: enable only (dropped %d patch writes; nothing is '
              'written to the chip at all)' % (before - len(block)))
    at = splice_point(cacts)

    # the add-on must not overwrite anything the car's script already writes
    car_w = {addr(r) for t, r in cacts if t == SEND and opcode(r) == 0xff05}
    blk_w = {addr(r) for t, r in block if t == SEND and opcode(r) == 0xff05}
    clash = car_w & blk_w
    if clash:
        raise SystemExit('refusing: %d addresses overlap, e.g. %s'
                         % (len(clash), hex(sorted(clash)[0])))

    merged = cacts[:at] + block + cacts[at:]
    with open(out, 'wb') as f:
        f.write(hdr)
        for _, raw in merged:
            f.write(raw)

    print('car    %s: %d records' % (car, len(cacts)))
    print('donor  %s: BLE block = records %d..%d (%d records)'
          % (donor, s, e, len(block)))
    print('spliced in after record %d (the last 0xFD80)' % (at - 1))
    print('wrote  %s: %d records' % (out, len(merged)))
    report(out)


if __name__ == '__main__':
    main()
