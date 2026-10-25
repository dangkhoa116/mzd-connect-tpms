"""Review regressions: quality metadata, BR correction and restart state."""
import os
import tempfile
from test_tpmsd import run_lua, decode_adv, BR, TP630, a_line

checks = 0
def check(name, ok):
    global checks
    checks += 1
    assert ok, name
    print('ok:', name)

def mai(address, company=0x1234, invalid=False):
    m = company.to_bytes(2,'little') + bytes.fromhex(address)[::-1]
    m += b''.join(bytes([23+i,30+i,8 if invalid else 0,i]) for i in range(4))
    return 'B %s -60 %s' % (address, (bytes([len(m)+1,255])+m).hex())

with tempfile.TemporaryDirectory() as d:
    sf, rf, bf = [os.path.join(d,n) for n in ('sensors','radio','brpsi')]
    def write(path,text):
        with open(path,'w') as f:f.write(text+'\n')
    address='a1b2c3d4e5f6'
    write(sf,'70mai '+address);write(rf,'all')
    j=run_lua([mai(address)],sensors_file=sf,radio_file=rf)
    check('70mai explicitly experimental in JSON', j['experimental'] is True)
    check('selection pending while boot configured connected route', j['pending_restart'] is True and j['radio_mode']=='all')
    check('company ID candidate metadata', j['receivers'][0]['company_id']==0x1234 and j['receivers'][0]['experimental'])
    write(rf,'scan')
    j=run_lua([mai(address)],sensors_file=sf,radio_file=rf)
    check('selection matches configured boot route', not j['pending_restart'])
    os.remove(sf)
    j=run_lua(['H scan -1 0'],radio_file=rf)
    check('clear selection pending until boot route changes', j['pending_restart'])
    write(rf,'all')
    j=run_lua(['H scan -1 0'],radio_file=rf)
    check('clear applied after connected route selected', not j['pending_restart'])
    write(rf,'scan; untrusted text')
    j=run_lua(['H scan -1 0'],radio_file=rf)
    check('invalid runtime marker is unknown, never executed', j['radio_mode']=='unknown')
    write(sf,'70mai '+address)
    j=run_lua([mai(address,invalid=True)],sensors_file=sf)
    check('all-invalid wheel records cannot produce live reading', not j['connected'] and all(t['p'] is None for t in j['tyres'].values()))
    j=run_lua([mai('010203040506',company=0x5678)],sensors_file=sf)
    check('different unknown candidate does not populate selected receiver', not j['connected'] and j['receivers'][0]['company_id']==0x5678)
    write(sf,'fl '+TP630[0]+' fr - rl - rr '+BR[0])
    j=run_lua([a_line(TP630,-60),a_line(BR,-60)],sensors_file=sf,times=[0,601])
    check('fresh BR cannot mask stale TP630 wheel', j['connected'] and j['tyres']['fl']['stale'] and j['tyres']['fl']['age']==601 and not j['tyres']['rr']['stale'])
    check('BR pressure marked estimated', j['tyres']['rr']['estimated'] and j['near'][0 if j['near'][0]['brand']=='BR' else 1]['estimated'])
    write(bf,'13.5')
    j=run_lua([a_line(BR,-60)],sensors_file=sf,br_file=bf)
    check('BR offset override agrees with independent decoder', j['tyres']['rr']['p']==decode_adv(bytes.fromhex(BR[1]),br_offset=13.5)[1]['p']==0.87)
    for bad in ('nan','inf','7.9','17.1','14.5; echo bad'):
        write(bf,bad)
        j=run_lua([a_line(BR,-60)],sensors_file=sf,br_file=bf)
        check('invalid BR offset falls back '+bad, j['tyres']['rr']['p']==0.8)
    negative=bytes.fromhex('0303a52708ff281d130050a376')
    j=run_lua(['A '+BR[0]+' -60 '+negative.hex()],sensors_file=sf)
    check('negative BR gauge is invalid, not silently zero', j['tyres']['rr']['p'] is None and j['tyres']['rr']['invalid'] and not j['connected'])
    check('reference also rejects negative BR gauge', decode_adv(negative)[1]['p'] is None)
print('%d review quality checks passed' % checks)
