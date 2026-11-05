/* Receiver settings/freshness checks. Run: node tpms/hmi/test_receivers.js */
'use strict';
const fs = require('fs');
const vm = require('vm');
const assert = require('assert');
const source = fs.readFileSync(__dirname + '/tpms.js', 'utf8');
function fn(name) {
    const start = source.indexOf('    function ' + name + '(');
    assert(start >= 0, name);
    const rest = source.slice(start);
    const next = rest.slice(1).search(/\n    function /);
    return next < 0 ? rest : rest.slice(0, next + 1);
}
const requests = [], timers = [];
const ctx = {
    T: {set: 'Settings', learnRow: 'TPMS devices', receiverGroup: 'Receivers', sensorGroup: 'Sensors', receiverNone: 'None', receiverTrial: 'experimental', receiverDefault: 'THACO', learnNone: 'None', saveFail: 'failed', restartRequired: 'Restart the car', connectedLimit: 'First receiver found', scanHint: 'Active scan may be needed', estimatedHint: 'BR is estimated', pendingRestart: 'Saved; restart the car'},
    state: {data: null, seqAt: Date.now()}, STALE_S: 30, SENSOR_STALE_S: 600,
    cmdSend: (path, cb) => {requests.push(path); cb(true);},
    setTimeout: (cb, ms) => timers.push(ms), poll: () => {},
    TYRE_KEYS: ['fl', 'fr', 'rl', 'rr'], learnRows: () => [], learnedMap: () => ({}),
    learnCount: () => '', learnName: o => o.brand, fmtPU: p => String(p), puLabel: () => 'bar', note: () => {}, Date
};
ctx.T.receiverTrialHint = '70mai experimental receiver';
vm.createContext(ctx);
for (const name of ['trialName', 'natPage', 'natSelect', 'natBack', 'fresh', 'problem', 'tyreLive', 'tyrePressure', 'readingTyre', 'savedPair']) vm.runInContext(fn(name), ctx);
assert.equal(ctx.natPage('receivers').items[0].checked, true);
assert.equal(ctx.natPage('receivers').items[1].disabled, true);
const id = 'a1b2c3d4e5f6';
ctx.state.data = {src: '70mai', receiver: id, receivers: [{id}, {id}]};
let p = ctx.natPage('receivers');
assert.equal(p.items.length, 5);
assert.equal(p.items[1].checked, true);
ctx.state.data.receivers = [];
assert.equal(ctx.natPage('receivers').items[1].checked, true, 'keep selected sleeping receiver');
ctx.learnRows = () => [{id: '123456789012', brand: 'TP630', p: 2.3, wheel: null}];
p = ctx.natPage('learn');
assert.equal(p.items.length, 2, 'two device categories');
assert.equal(p.items[0].appData, 'receivers');
assert.equal(p.items[1].appData, 'sensors');
assert.equal(ctx.natPage('receivers').items.length, 5, 'receivers exclude individual sensors');
p = ctx.natPage('sensors');
assert.equal(p.items.length, 3, 'individual sensors exclude receivers');
assert.equal(p.items[0].appData.near, '123456789012');
const navigation = [];
ctx.natBuild = (page, row) => navigation.push([page, row]);
ctx.nat = {page: 'receivers'}; ctx.natBack();
ctx.nat = {page: 'sensors'}; ctx.natBack();
ctx.nat = {page: 'learnw'}; ctx.natBack();
assert.deepEqual(navigation, [['learn', 0], ['learn', 1], ['sensors', 0]]);
// natSelect ignores a pick unless it comes from the open list (not one
// sliding or fading away), so the picks below come from an open one
ctx.nat = {layer: {}, list: null};
ctx.natSelect(null, 'receivers');
ctx.natSelect(null, 'sensors');
assert.deepEqual(navigation.slice(-2), [['receivers', 0], ['sensors', 0]]);
ctx.natSelect(null, {receiver: id});
ctx.natSelect(null, {receiver: 'default'});
assert.deepEqual(requests, ['receiver?id=' + id, 'learn?clear=1']);
assert.deepEqual(timers, [3500, 3500]);
assert(ctx.fresh({src: '70mai', connected: true, age: 599, seq: 1}));
assert(!ctx.fresh({src: '70mai', connected: true, age: 601, seq: 1}));
assert(!ctx.fresh({connected: true, age: 31, seq: 1}), 'THACO timeout unchanged');
assert.equal(ctx.problem({low_batt: true}, null), 'batt');
assert.equal(ctx.problem({low_batt: false}, null), null);
const lim = {low: 1.8, high: 3.2, temp: 75};
assert.equal(ctx.problem({p: 2.3, temp: 30, alarm: true, leak: true, fault: false}, lim), 'alarm', '70mai leak shown within the limits');
assert.equal(ctx.problem({p: 2.3, temp: 30, alarm: true, leak: false, fault: true}, lim), 'alarm', '70mai fault shown within the limits');
assert.equal(ctx.problem({p: 2.3, temp: 30, alarm: true}, lim), null, 'a generic alarm is still judged by the limits');
assert.equal(ctx.problem({p: 1.5, temp: 30, alarm: true, leak: true}, lim), 'low', 'low pressure first');
assert.equal(ctx.problem({p: 2.3, leak: true, stale: true}, lim), null, 'a stale leak is not shown');
ctx.state.data = {src: 'icar', experimental: true};
assert.equal(ctx.natPage('receivers').items[0].checked, true, 'ICAR uses the connected receiver source');
assert.equal(ctx.natPage('learn').items[0].label1, 'ICAR (experimental)');
assert(ctx.fresh({src: 'icar', connected: true, age: 599, seq: 1}));
assert(!ctx.fresh({src: 'icar', connected: true, age: 601, seq: 1}));
ctx.state.seqAt = Date.now() - 31000;
assert(!ctx.fresh({src: 'icar', connected: true, age: 1, seq: 1}), 'ICAR still checks daemon liveness');
ctx.state.data = {src: 'tw50', experimental: true};
assert.equal(ctx.natPage('receivers').items[0].checked, true, 'TW50 uses the connected receiver source');
assert.equal(ctx.natPage('learn').items[0].label1, 'VIETMAP TW50 (experimental)');
ctx.state.seqAt = Date.now();
assert(ctx.fresh({src: 'tw50', connected: true, age: 599, seq: 1}));
assert(!ctx.fresh({src: 'tw50', connected: true, age: 601, seq: 1}));
ctx.state.data = {src: 'sensors'};
assert.equal(ctx.natPage('learn').items[0].label1, '', 'learnt sensors show no receiver name');
console.log('70mai, ICAR and TW50 HMI checks passed');
ctx.state.data = {src:'70mai', experimental:true, receiver:id, pending_restart:true, receivers:[{id,company_id:0x1234}]};
p = ctx.natPage('receivers');
assert(p.items[1].text1.includes('CID 1234'));
assert(p.items.some(x => x.text1 === ctx.T.receiverTrialHint), 'trial explanation has its own visible row');
assert.equal(p.items[1].label1, 'experimental');
assert(p.items.some(x => x.text1 === ctx.T.pendingRestart));
assert(p.items.some(x => x.text1 === ctx.T.connectedLimit));
assert(ctx.natPage('sensors').items.some(x => x.text1 === ctx.T.scanHint));
assert(ctx.natPage('sensors').items.some(x => x.text1 === ctx.T.estimatedHint));
assert.equal(ctx.tyreLive(true, {p:2.3,stale:true}), false);
assert.equal(ctx.tyreLive(true, {p:null,invalid:true}), false);
assert.equal(ctx.tyreLive(true, {p:2.3,stale:false}), true);
assert.equal(ctx.tyrePressure({p:0.8,estimated:true}), '~0.8');
assert.equal(ctx.problem({p:0.1,temp:200,alarm:true,stale:true}, {low:1.8,temp:75}), null);
assert.equal(ctx.readingTyre(false,{tyres:{fl:{p:null,invalid:true}}},null,'fl').invalid,true);
assert.equal(ctx.readingTyre(false,{tyres:{fl:{p:2.3,stale:true}}},null,'fl').stale,true);
for (const flag of ['estimated','stale','invalid']) assert.equal(ctx.savedPair({p:2.3,temp:30,[flag]:true}), '-,-');
assert.equal(ctx.savedPair({p:2.3,temp:30}), '2.3,30', 'THACO exact saved format unchanged');
vm.runInContext(fn('learnWheel'), ctx);
vm.runInContext(fn('learnRows'), ctx);
ctx.state.data = {near:[{id:'112233445566',brand:'BR',p:2.3,estimated:true,invalid:false}]};
assert.equal(ctx.learnRows()[0].estimated, true, 'sensor list preserves BR quality metadata');
const notices = [];
ctx.note = s => notices.push(s);
ctx.cmdSend = (path, cb) => cb(undefined);
ctx.nat = {layer:{}, list:null};
ctx.natSelect(null, {receiver:id});
assert.equal(notices.pop(),ctx.T.restartRequired,'unconfirmed image fallback must not claim saved');
console.log('Review HMI metadata/pending/per-wheel stale checks passed');
