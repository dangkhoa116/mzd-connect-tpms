"""Manual discovery on Mazda List2Ctrl, fake_mmui + synthetic loopback."""
import os
from pathlib import Path
from sim_check_frames import OUT, open_app, post, session, sync_playwright
from check_tpms_settings import settings, ntap, nrows, nback, ntitle

def run(page, errors):
    vi = os.environ.get('TPMS_BLE_LANG') == 'vi'
    labels = {'TPMS devices':'Thiết bị TPMS', 'Receivers · 4 wheels':'Bộ thu · 4 bánh',
              'Scan BLE devices':'Quét thiết bị BLE', 'Back':'Quay lại', 'Saved receiver':'Bộ đã lưu',
              'Cancel scheduled scan':'Hủy lịch quét', 'Device details':'Chi tiết thiết bị',
              'Advertised UUID':'UUID quảng bá', 'Yes':'Có', 'After restart':'Sau khi khởi động lại',
              'Diagnostics':'Chẩn đoán', 'Accepted readings':'Số đo hợp lệ'}
    def tr(text):
        return labels.get(text, text) if vi else text
    posts = []
    expired = set()
    state = {'active':'discovery', 'desired':'auto', 'state':'scanning', 'hold':True,
             'scan':'active', 'rounds':1, 'valid_wheels':0, 'scan_next':False}
    seq = 1000
    def feed(route):
        nonlocal seq
        seq += 1
        route.fulfill(json={'seq':seq,'connected':False,'tyres':{},'cfg':{},
                            'ble':state,'pending_restart':state['hold'] or state['scan_next']},
                      headers={'Access-Control-Allow-Origin':'*'})
    def api(route):
        if route.request.method=='POST':
            posts.append(route.request.post_data)
            if route.request.url.endswith('/scan-next'):
                state.update(scan_next=posts[-1].endswith('enable=1'))
            else:
                state.update(saved={'suffix':'12ab','profile':'icar'},desired='gatt')
        rows=[{'id':str(i),'name':'TPMS','suffix':suffix,'age':1,'connectable':True,
               'type':'public','rssi':-40-i,'hint':'T','services':'FFE0','save':True}
              for i,suffix in enumerate(['12ab','38cd'],1) if i not in expired]
        route.fulfill(json={'session':'123','rev':str(len(posts)),'rows':rows},
                      headers={'Access-Control-Allow-Origin':'http://127.0.0.1:8800'})
    page.route('**/tmp/tpms/data.json*',feed)
    page.route('http://127.0.0.1:8766/data*',feed)
    page.route('http://127.0.0.1:8766/ble/*',api)
    def tap(text):
        assert ntap(page,tr(text)), (text,nrows(page),errors)
    def shot(name):
        page.screenshot(path=str(Path(OUT)/('ble-'+name+'.png')))
        print(name,nrows(page),flush=True)
    try:
        open_app(page)
        settings(page)
        if vi and ntitle(page) == 'Settings':
            tap('Language')
            tap('Tiếng Việt')
            nback(page)
        tap('TPMS devices')
        tap('Receivers · 4 wheels')
        shot('receivers')
        assert len(nrows(page)) == 3 and nrows(page)[0][0] == tr('Scan BLE devices')
        tap('Scan BLE devices')
        page.wait_for_timeout(1500)
        shot('scan')
        tap('TPMS · …38CD')
        expired.add(2)
        page.wait_for_timeout(2200)
        assert not any(r[0]=='ICAR' for r in nrows(page))
        tap('Back')
        tap('TPMS · …12AB')
        shot('pick')
        assert [r[0] for r in nrows(page)][1:4] == ['ICAR','THACO','VIETMAP TW50']
        tap('Device details')
        shot('details')
        assert any(r[:2]==[tr('Advertised UUID'),'FFE0'] for r in nrows(page))
        nback(page)
        assert 'focus' in nrows(page)[4][2]
        tap('ICAR')
        assert page.locator('.tpmsNatAsk').count()
        page.keyboard.press('Backspace')
        page.wait_for_timeout(600)
        assert not posts
        tap('ICAR')
        page.locator('.tpmsNatAsk').get_by_text(tr('Yes'),exact=True).first.click(timeout=4000)
        page.wait_for_timeout(1800)
        shot('saved')
        assert len(nrows(page)) == 4 and nrows(page)[-1][0] == tr('After restart')
        assert posts==['rev=0&session=123&id=1&profile=icar'],posts
        tap('Saved receiver')
        shot('manage')
        tap('Diagnostics')
        shot('pending')
        assert len(nrows(page)) == 3
        tap('Back')
        nback(page)
        assert any(r[0]==tr('Scan BLE devices') for r in nrows(page))
        state.update(active='gatt', state='search', hold=False, accepted=0, rejected=0)
        page.wait_for_timeout(3100)
        shot('search')
        assert not any(r[0]==tr('After restart') for r in nrows(page))
        tap('Saved receiver')
        tap('Diagnostics')
        shot('diagnostics')
        assert any(r[:2]==[tr('Accepted readings'),'0'] for r in nrows(page))
        nback(page)
        nback(page)
        tap('Scan BLE devices')
        page.locator('.tpmsNatAsk').get_by_text(tr('Yes'),exact=True).first.click(timeout=4000)
        page.wait_for_timeout(3100)
        shot('scheduled')
        tap('Cancel scheduled scan')
        page.locator('.tpmsNatAsk').get_by_text(tr('Yes'),exact=True).first.click(timeout=4000)
        page.wait_for_timeout(1500)
        assert posts[1:]==['rev=1&enable=1','rev=2&enable=0'],posts
        assert not errors,errors
    except Exception:
        shot('error')
        print(errors)
        raise

if __name__=='__main__':
    os.makedirs(OUT,exist_ok=True)
    post('tpms',{'reset':True})
    with sync_playwright() as p:
        assert not session(p,'window.TPMS_NATIVE=true;window.TPMS_WS=false;',run)
    print('PASS BLE picker, expiry, cancel, save, Back, schedule and cancel scan')
