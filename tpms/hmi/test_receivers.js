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
    T: {set: 'Settings', learnRow: 'TPMS devices', receiverGroup: 'Receivers', sensorGroup: 'Sensors', receiverNone: 'None', receiverTrial: 'experimental', receiverDefault: 'THACO', learnNone: 'None', saveFail: 'failed'},
    state: {data: null, seqAt: Date.now()}, STALE_S: 30, SENSOR_STALE_S: 600,
    cmdSend: (path, cb) => {requests.push(path); cb(true);},
    setTimeout: (cb, ms) => timers.push(ms), poll: () => {},
    TYRE_KEYS: ['fl', 'fr', 'rl', 'rr'], learnRows: () => [], learnedMap: () => ({}),
    learnCount: () => '', learnName: o => o.brand, fmtPU: p => String(p), puLabel: () => 'bar', note: () => {}, Date
};
vm.createContext(ctx);
for (const name of ['natPage', 'natSelect', 'natBack', 'fresh', 'problem']) vm.runInContext(fn(name), ctx);
assert.equal(ctx.natPage('receivers').items[0].checked, true);
assert.equal(ctx.natPage('receivers').items[1].disabled, true);
const id = 'a1b2c3d4e5f6';
ctx.state.data = {src: '70mai', receiver: id, receivers: [{id}, {id}]};
let p = ctx.natPage('receivers');
assert.equal(p.items.length, 2);
assert.equal(p.items[1].checked, true);
ctx.state.data.receivers = [];
assert.equal(ctx.natPage('receivers').items[1].checked, true, 'keep selected sleeping receiver');
ctx.learnRows = () => [{id: '123456789012', brand: 'TP630', p: 2.3, wheel: null}];
p = ctx.natPage('learn');
assert.equal(p.items.length, 2, 'two device categories');
assert.equal(p.items[0].appData, 'receivers');
assert.equal(p.items[1].appData, 'sensors');
assert.equal(ctx.natPage('receivers').items.length, 2, 'receivers exclude individual sensors');
p = ctx.natPage('sensors');
assert.equal(p.items.length, 1, 'individual sensors exclude receivers');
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
ctx.state.data = {src: 'icar', experimental: true};
assert.equal(ctx.natPage('receivers').items[0].checked, true, 'ICAR uses the connected receiver source');
assert.equal(ctx.natPage('learn').items[0].label1, 'ICAR (experimental)');
assert(ctx.fresh({src: 'icar', connected: true, age: 599, seq: 1}));
assert(!ctx.fresh({src: 'icar', connected: true, age: 601, seq: 1}));
ctx.state.seqAt = Date.now() - 31000;
assert(!ctx.fresh({src: 'icar', connected: true, age: 1, seq: 1}), 'ICAR still checks daemon liveness');
console.log('70mai and ICAR HMI checks passed');
