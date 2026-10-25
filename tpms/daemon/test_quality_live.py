"""Linux FIFO regression: invalid ICAR must publish without waiting for HB."""
import json,os,shutil,subprocess,tempfile,time
from pathlib import Path
assert os.name=='posix' and shutil.which('lua5.1'), 'Run on Linux with Lua5.1 and native FIFO support'
daemon=Path(__file__).with_name('tpmsd.lua')
def packet(pressure=23):
    b=[0xfc,8,1,1,0,pressure,30,0,0];x=0
    for v in b:x^=v
    return bytes(b+[x]).hex()
with tempfile.TemporaryDirectory(prefix='tpms-quality-') as d:
    root=Path(d);fifo=root/'input';os.mkfifo(fifo)
    out=root/'data.json'
    with open(root/'log','wb') as log:
        p=subprocess.Popen(['lua5.1',str(daemon),'--dev',str(fifo),'--out',str(out),
                            '--cfg',str(root/'cfg'),'--map',str(root/'map'),
                            '--last',str(root/'last'),'--sensors',str(root/'sensors'),
                            '--brpsi',str(root/'brpsi')],stdout=log,stderr=log)
        fd=os.open(fifo,os.O_RDWR|os.O_NONBLOCK)
        def await_value(predicate):
            until=time.monotonic()+3
            while time.monotonic()<until:
                try:
                    j=json.loads(out.read_text())
                    if predicate(j):return j
                except (FileNotFoundError,json.JSONDecodeError):pass
                time.sleep(.03)
            raise AssertionError('FIFO result missing: '+(out.read_text() if out.exists() else 'no JSON'))
        try:
            os.write(fd,('H up 0 -60\nI profile icar\nC '+packet()+'\n').encode())
            j=await_value(lambda j:j['tyres']['fl']['p']==2.3)
            print('PASS real FIFO publishes valid ICAR')
            seq=j['seq']
            os.write(fd,('C '+packet(255)+'\n').encode())
            await_value(lambda j:j['seq']>seq and j['tyres']['fl'].get('invalid') and j['tyres']['fl']['p'] is None)
            print('PASS real FIFO immediately publishes invalid ICAR without heartbeat')
        finally:
            os.close(fd);p.terminate()
            try:p.wait(timeout=3)
            except subprocess.TimeoutExpired:p.kill();p.wait()
print('2 live FIFO quality checks passed')
