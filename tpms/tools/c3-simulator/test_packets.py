"""Build firmware's actual packet generator, decode its output with real Lua daemon.
Run in WSL with g++ and Python/lupa.lua51. No ESP32/radio involved.
"""
from pathlib import Path
import subprocess,sys,tempfile
HERE=Path(__file__).resolve().parent
sys.path.insert(0,str(HERE.parents[1]/'daemon'))
from test_tpmsd import run_lua

with tempfile.TemporaryDirectory() as d:
    exe=Path(d)/'packets'
    subprocess.run(['g++','-std=c++11','-Wall','-Wextra','-Werror',str(HERE/'test_packets.cpp'),'-o',str(exe)],check=True)
    raw=subprocess.check_output([str(exe)],text=True)
    groups=raw.split('CASE ')[1:]
    assert len(groups)==3
    count=0
    for chunk in groups:
        rows=chunk.splitlines();case=int(rows[0]); lines=rows[1:]
        expected_p=[1.4 if case==1 else 2.3,2.4,2.5,2.6]
        expected_t=[30,31,32,90 if case==2 else 33]
        for tag in ('F','C','B'):
            chosen=[x for x in lines if x.startswith(tag+' ')]
            if tag=='B':
                mf=Path(d)/'sensors';mf.write_text('70mai a1b2c3d4e5f6\n')
                j=run_lua(chosen+['H up 0 -50'],sensors_file=str(mf))
                assert len(bytes.fromhex(chosen[0].split()[3]))==29,'must fit primary BLE advertising'
                assert j['src']=='70mai'
            else:
                j=run_lua(chosen+['H up 0 -50'])
            for i,k in enumerate(('fl','fr','rl','rr')):
                assert j['tyres'][k]['p']==expected_p[i],(tag,case,k,j)
                assert j['tyres'][k]['temp']==expected_t[i],(tag,case,k,j)
                if tag!='C':
                    assert j['tyres'][k]['alarm']==((case==1 and i==0) or (case==2 and i==3)),(tag,case,k,j)
                count+=1
            assert j['connected'],j
            print('PASS',tag,'scenario',case,'four-wheel Lua decoder agreement')
    print(count,'wheel/scenario checks + captured THACO checksums + 29-byte BLE payload PASS')
