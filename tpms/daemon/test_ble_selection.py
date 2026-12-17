"""Linux/WSL: real Lua processes, synthetic advertisements and GATT data."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time

HERE = Path(__file__).parent
MAC = 'aabbccdd12ab'
PIN = 'gatt public '+MAC+' icar'
NORMAL = 'fc09000100015c1e0000b7'


def run(root):
    def put(name, text):
        (root / name).write_text(text+'\n')

    def call(path, body=None, origin='null', status=200):
        method = 'GET' if body is None else 'POST'
        body = body or ''
        raw = (f'{method} /{path} HTTP/1.1\r\nHost: 127.0.0.1:8766\r\n'
               f'Origin: {origin}\r\nContent-Length: {len(body)}\r\n\r\n{body}')
        reply = subprocess.check_output(['lua5.1', HERE/'tpms-cmd.lua', '--data', root/'data.json',
                                         '--sensors', root/'sensors', '--map', root/'map', '--last', root/'last'],
                                        input=raw.encode()).decode()
        assert int(reply.split()[1]) == status, (raw, reply)
        if path.startswith('ble/'):
            assert 'Access-Control-Allow-Origin: *' not in reply
        if status == 200:
            return json.loads(reply.split('\r\n\r\n')[1])

    def daemon(*lines):
        put('frames', '\n'.join(lines))
        return json.loads(subprocess.check_output(['lua5.1', HERE/'tpmsd.lua',
            '--once', root/'frames', '--out', root/'data.json', '--cfg', root/'cfg',
            '--sensors', root/'sensors', '--last', root/'last', '--map', root/'map']))

    def listing():
        return call('ble/list')

    def post(path, fields, status=200, rev=None):
        return call('ble/'+path, 'rev='+(rev or listing()['rev'])+'&'+fields, status=status)

    call('ble/list', status=409)
    put('ble-boot', 'auto')
    put('radio-mode', 'all')
    call('ble/list', origin='https://other.example', status=400)
    rev = listing()['rev']
    post('scan-next', 'enable=1')
    assert daemon('H scan -1 0')['ble']['scan_next']
    post('scan-next', 'enable=0', 409, rev)
    call('learn?clear=1', status=409)
    post('scan-next', 'enable=0')
    assert not (root/'scan-next').exists()
    print('PASS boot gate, origin, revision, schedule and cancel')

    put('ble-boot', 'discovery')
    put('radio-mode', 'scan')
    j = daemon('J passive 1', 'D 1 0 '+MAC+' 0 -40 - 020106',
               'D 1 0 '+MAC+' 4 -45 T 050954504d530303e0ff',
               'D 1 1 '+MAC+' 0 -50 - 020106',
               'D 1 1 c001020312ab 0 -60 - 04093c223e',
               'D 1 0 000000000007 4 -42 - 020106',
               'D 1 0 000000000008 0 -42 B 020106',
               'D 1 0 000000000009 0 -42 - 0c0106',
               'H scan -1 0')
    assert j['ble']['scan']=='passive' and j['ble']['hold'] and not j['connected']
    info = listing()
    assert MAC not in json.dumps(info) and MAC not in json.dumps(j)
    rows = {r['id']:r for r in info['rows']}
    assert len(rows)==5, info
    assert rows['1']['name']=='TPMS' and rows['1']['services']=='FFE0' and rows['1']['save']
    assert not rows['2']['save'] and rows['3']['save'] and rows['3']['name']=='...'
    assert not rows['4']['save'] and not rows['5']['save']
    fields = 'session='+info['session']+'&id=1&profile=icar'
    post('select', fields+'&profile=tw50', 400)
    post('select', fields.replace('id=1','id=2'),409)
    post('select', fields.replace(info['session'],'123'),409)
    put('sensors','70mai 112233445566')
    (root/'sensors.tmp').mkdir()
    post('select',fields,500)
    (root/'sensors.tmp').rmdir()
    assert (root/'sensors').read_text().strip()=='70mai 112233445566'
    post('select', fields)
    assert (root/'sensors').read_text().strip()==PIN
    assert daemon('H scan -1 0')['pending_restart']
    print('PASS merged scan response, private/static, TX-only, 70mai, no MAC, malformed data')

    put('ble-boot', PIN)
    put('radio-mode','all')
    put('last','t 1791812659 fl 2.4 30 fr 2.4 30 rl 2.4 31 rr 2.3 30')
    j = daemon('K 1 C '+NORMAL[:-2]+'b6', 'K 1 C '+NORMAL, 'K 1 icar H up 0 -45')
    assert (j['ble']['accepted'],j['ble']['rejected'])==(1,1)
    assert j['connected'] and not j['pending_restart'] and j['tyres']['fl']['p']==2.4
    assert 'last' not in j and j['ble']['valid_wheels']==1
    j = daemon('K 1 C '+NORMAL,'K 2 gatt H up 0 -42','K 1 C '+NORMAL,'C '+NORMAL)
    assert not j['connected'] and j['tyres']['fl']['p'] is None
    assert j['ble']['accepted']==0
    j = daemon('K 2 ambiguous H absent -1 0')
    assert j['ble']['state']=='ambiguous'
    j = daemon('K 1 V 8081f0001e320000000000','K 1 icar H up 0 -42')
    assert not j['connected']
    call('last?t=1791812659&fl=2.4,30', status=409)
    post('profile','profile=tw50')
    assert not (root/'last').exists()
    j = daemon('K 1 C '+NORMAL,'K 1 icar H up 0 -45')
    assert not j['connected'] and j['pending_restart'] and j['tyres']['fl']['p'] is None
    post('forget','confirm=1')
    assert daemon('H up 0 -50')['pending_restart']
    assert (root/'sensors').read_text().strip()=='fl - fr - rl - rr -'
    print('PASS epoch, late daemon, source isolation, profile and forget')
    put('ble-boot','discovery')
    daemon('A '+MAC+' -50 020106', 'D 1 0 '+MAC+' 0 -40 T 0d09'+MAC.encode().hex())
    assert MAC not in str(listing()) and MAC not in str(daemon('A '+MAC+' -50 020106'))
    post('source','receiver='+MAC)
    assert (root/'sensors').read_text().strip()=='70mai '+MAC
    post('source','w=fr&id='+MAC)
    assert (root/'sensors').read_text().strip()=='fl - fr '+MAC+' rl - rr -'
    j = daemon('H scan -1 0')
    assert j['learned']['fr']==MAC and not j['connected'] and 'src' not in j
    put('ble-boot', PIN)
    assert daemon('K 1 C '+NORMAL,'K 1 icar H up 0 -45')['ble']['hold']
    put('ble-boot','discovery')
    daemon(*[f'D 1 0 {i:012x} 0 -44 - 020106' for i in range(50)])
    assert len(listing()['rows'])==32
    put('ble-list','f'*32+'\n1 0 '+MAC+' 0.00 -1.00 -55 -  ')
    post('select','session='+'f'*32+'&id=1&profile=auto',409)
    print('PASS bounded cache, expired candidate')
    put('sensors',PIN)
    put('ble-boot','gatt public aabbccdd38cd icar')
    put('radio-mode','all')
    j=daemon('K 1 C '+NORMAL, 'K 1 icar H up 0 -40')
    assert j['pending_restart'] and j['ble']['hold'] and not j['connected'] and not j['tyres']['fl']['p']
    put('sensors','gatt invalid')
    put('ble-boot','invalid')
    j=daemon('H scan -1 0')
    assert j['ble']['state']=='invalid' and not j['connected']
    post('forget','confirm=1')
    put('ble-boot','auto')
    assert daemon('H scan -1 0')['ble']['desired']=='auto'
    print('PASS different receivers in all mode, broken selection recovery')

    def request(mode):
        ident, value = (root/'ble-control').read_text().strip().split()
        assert len(ident)==16 and value==mode, (ident,value)
        return ident

    zero='0'*16
    post('scan-now','enable=1',409)
    assert daemon('R '+zero+' live','X '+zero+' live H scan -1 0')['ble']['runtime']
    assert listing()['runtime']
    old=(root/'sensors').read_bytes()
    post('scan-now','enable=1')
    token=request('da')
    assert listing()['switching'] and not listing()['rows']
    call('learn?clear=1', status=409)
    post('scan-now','enable=1',409)
    j=daemon('R '+zero+' live','X '+zero+' live C '+NORMAL)
    assert j['ble']['switching'] and j['ble']['hold'] and not j['connected']
    post('scan-now','enable=0')
    resume=request('a')
    assert resume!=token and (root/'sensors').read_bytes()==old
    j=daemon('R '+resume+' live','X '+resume+' live H scan -1 0')
    assert not j['ble']['hold'] and not j['pending_restart']
    print('PASS live start, cancel before ACK, persistent selection untouched')

    post('scan-now','enable=1')
    token=request('da')
    def scan(t):
        return daemon('R '+t+' live','X '+t+' live J active 1',
                      'X '+t+' live D 1 0 '+MAC+' 0 -45 T 0303e0ff','X '+t+' live H scan -1 0')
    j=scan(token)
    assert j['ble']['temporary'] and not j['pending_restart'] and j['radio_mode']=='scan'
    info=listing()
    assert info['scanning'] and info['rows'][0]['save'],info
    fields='session='+info['session']+'&id=1&profile=icar'
    j=daemon('R '+token+' back','X '+token+' back H scan -1 0','X '+token+' live C '+NORMAL)
    assert not j['ble']['temporary'] and not j['connected'] and j['ble']['active']=='auto'
    post('select',fields,409)
    post('scan-now','enable=0',409)
    post('scan-now','enable=1')
    new=request('da')
    scan(new)
    post('select',fields,409)
    post('select','session='+listing()['session']+'&id=1&profile=icar')
    pin=request('0i'+MAC)
    j=daemon('R '+pin+' live','X '+new+' live K 1 C '+NORMAL,'K 1 C '+NORMAL,
             'X '+pin+' live K 1 icar H up 0 -40')
    assert not j['connected'] and j['ble']['accepted']==0
    j=daemon('R '+pin+' live','X '+pin+' live K 1 C '+NORMAL,'X '+pin+' live K 1 icar H up 0 -40')
    assert j['connected'] and j['ble']['accepted']==1 and not j['pending_restart']
    post('scan-now','enable=1')
    token=request('d0i'+MAC)
    scan(token)
    post('source','w=fr&id='+MAC)
    ident=request('s')
    j=daemon('R '+ident+' live','X '+ident+' live H scan -1 0')
    assert j['learned']['fr']==MAC and j['radio_mode']=='scan' and not j['pending_restart']
    post('source','receiver='+MAC)
    ident=request('m')
    j=daemon('R '+ident+' live','X '+ident+' live H scan -1 0')
    assert j['ble']['active']=='70mai' and not j['pending_restart']
    put('ble-live',ident+' live 999999999999')  # invalid even on a freshly started WSL
    post('scan-now','enable=1',409)
    j=daemon('R '+ident+' off')
    assert not j['ble']['runtime'] and not j['connected']
    print('PASS timeout, stale session, generation isolation, ICAR, individual wheels, 70mai, offline')

    # One long-lived reader. Exercise the same cfg cache, ACK files and
    # selection endpoints used by the HMI while simulated FIFO events arrive.
    fifo=root/'input'
    os.mkfifo(fifo)
    fd=os.open(fifo,os.O_RDWR | os.O_NONBLOCK)
    proc=subprocess.Popen(['lua5.1',HERE/'tpmsd.lua','--dev',fifo,'--out',root/'data.json',
                           '--map',root/'map','--cfg',root/'cfg','--last',root/'last',
                           '--sensors',root/'sensors'])
    def send(*lines):
        os.write(fd,('\n'.join(lines)+'\n').encode())
    def wait_for(check):
        end=time.monotonic()+4
        while time.monotonic()<end:
            if (root/'data.json').exists():
                data=json.loads((root/'data.json').read_text())
                if check(data): return data
            time.sleep(.03)
        raise AssertionError((proc.poll(),(root/'data.json').read_text()))
    try:
        send('R '+ident+' live','X '+ident+' live H scan -1 0')
        wait_for(lambda d:d['ble']['runtime'])
        post('scan-now','enable=1')
        live=request('dm')
        send('R '+live+' live','X '+live+' live H scan -1 0')
        wait_for(lambda d:d['ble']['temporary'])
        time.sleep(1.05)
        send('X '+live+' live D 1 0 '+MAC+' 0 -41 T 0303e0ff','X '+live+' live H scan -1 0')
        wait_for(lambda d:bool(listing()['rows']))
        post('select','session='+listing()['session']+'&id=1&profile=icar')
        chosen=request('0i'+MAC)
        send('R '+chosen+' live','X '+chosen+' live K 1 C '+NORMAL,'X '+chosen+' live K 1 icar H up 0 -44')
        wait_for(lambda d:d['connected'] and d['tyres']['fl']['p']==2.4)
        post('scan-now','enable=1')
        live=request('d0i'+MAC)
        send('R '+live+' live','X '+chosen+' live K 1 C '+NORMAL,'X '+live+' live H scan -1 0')
        d=wait_for(lambda d:d['ble']['temporary'])
        assert d['tyres']['fl']['p'] is None and not d['connected']
        send('R '+live+' back','X '+live+' back K 2 icar H up 0 -41')
        d=wait_for(lambda d:d['ble']['active']=='gatt' and d['bridge']=='up')
        assert not d['connected'] and not d['pending_restart']
        print('PASS persistent FIFO reader, discovery -> ICAR -> timeout, no stale pressure')
    finally:
        os.close(fd)
        proc.terminate()
        proc.wait(timeout=3)


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='tpms-ble-') as tmp:
        run(Path(tmp))
