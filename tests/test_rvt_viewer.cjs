'use strict';

const assert = require('node:assert/strict');
const {readFileSync} = require('node:fs');
const {join} = require('node:path');
const {test} = require('node:test');
const {runInThisContext} = require('node:vm');
const {gzipSync} = require('node:zlib');

for (const script of ['rvt_page_store.js', 'rvt_reader.js', 'source_replay.js']) {
    const filename = join(__dirname, '../tools/viewer', script);
    runInThisContext(readFileSync(filename, 'utf8'), {filename});
}

const satpField = 89;
const ifState = 11;
const wbState = 67;
const sv39 = 1n << 63n;
const flush = 4 << 9;
const supervisor = 1 | (1 << 12);

function row(flags, satp, fields) {
    const result = new Array(104).fill(0n);
    result[2] = BigInt(flags);
    result[satpField] = satp;
    for (const [field, values] of fields) {
        for (const [offset, value] of values.entries()) result[field + offset] = BigInt(value);
    }
    return result;
}

function encodeBlock(rows) {
    const modes = Buffer.alloc(26);
    const columns = [];
    for (let field = 0; field < 104; field += 1) {
        if (rows.every(row => row[field] === 0n)) continue;
        modes[field >>> 2] |= 1 << (2 * (field % 4));
        let previous = 0n;
        for (const row of rows) {
            let delta = row[field] ^ previous;
            previous = row[field];
            while (delta >= 128n) {
                columns.push(Number(delta & 127n) | 128);
                delta >>= 7n;
            }
            columns.push(Number(delta));
        }
    }
    const count = Buffer.alloc(2);
    count.writeUInt16LE(rows.length);
    return Buffer.concat([count, modes, Buffer.from(columns)]);
}

function openTrace(...blocks) {
    return readRvtTrace(new Blob([gzipSync(Buffer.concat([
        Buffer.from([82, 86, 84, 50, 64, 0]), ...blocks, Buffer.alloc(2)
    ]))]));
}

test('RVT replay groups by effective page-table root across privilege and block boundaries', async () => {
    const rootA = sv39 | 0x187f73n;
    const rootB = sv39 | 0x187f6cn;
    const csrw = 0x18051073;
    const sret = 0x10200073;
    const kernelPc = 0x80000000;
    const wordA = 0x00000517;
    const wordB = 0xfe010113;
    const first = encodeBlock([
        row(supervisor, 0n, [[ifState, [1, kernelPc, csrw]]]),
        row(supervisor | flush, rootA, [[wbState, [5, kernelPc, csrw]]]),
        row(supervisor, rootA, [[ifState, [1, kernelPc + 4, sret]]]),
        row(1 | flush, rootA, [[wbState, [5, kernelPc + 4, sret]]]),
        row(0, rootA, [[ifState, [1, 0, wordA]]]),
        row((1 << 12) | flush, rootA, [[wbState, [6, 0, wordA, 9]]]),
        row(supervisor, rootA, [[ifState, [1, kernelPc, csrw]]])
    ]);
    const second = encodeBlock([
        row(supervisor | flush, rootB, [[wbState, [5, kernelPc, csrw]]]),
        row(supervisor, rootB, [[ifState, [1, kernelPc, csrw]]]),
        row(supervisor, rootB, [[ifState, [1, kernelPc + 4, sret]]]),
        row(1 | flush, rootB, [[wbState, [5, kernelPc + 4, sret]]]),
        row(0, rootB, [[ifState, [1, 0, wordB]]]),
        row(0, rootB, [[ifState, [1, 4, 0, 13]]]),
        row((3 << 12) | flush, rootB, [[wbState, [6, 0, wordB, 9]]]),
        row(3 | (3 << 12), rootB, [[ifState, [1, 0, 0x13]]])
    ]);
    const trace = await openTrace(first, second);
    try {
        await trace.done;
        assert.deepEqual([3, 4, 6, 8, 14, 15].map(cycle => trace.privilegeAt(cycle)), [1, 0, 1, 1, 3, 3]);
        await trace.prepare(8);
        const switched = trace.frameAt(8);
        const supervisorB = trace.frameAt(9);
        assert.equal(switched.group, supervisorB.stages.IF.group);
        assert.notEqual(switched.stages.WB.group, supervisorB.stages.IF.group);
        const userB = trace.frameAt(12);
        assert.equal(userB.stages.IF.group, supervisorB.stages.IF.group);
        assert.equal(supervisorB.fetchPriv, 1);
        assert.equal(userB.fetchPriv, 0);
        assert.equal(trace.frameAt(13).stages.IF.group, 'unknown');
        assert.equal(trace.instructionGroups.get(userB.group).words.has(4), false);
        assert.equal(trace.frameAt(14).stages.WB.group, userB.group);
        assert.equal(trace.frameAt(14).fetchPriv, 0);
        assert.equal(trace.frameAt(15).stages.IF.group, 0);
        assert.equal(trace.instructionGroups.get(0).words.get(0), 0x13);

        await trace.prepare(5);
        const userA = trace.frameAt(5).stages.IF.group;
        assert.notEqual(userA, userB.group);
        assert.equal(trace.instructionGroups.get(userA).words.get(0), wordA);
        assert.equal(trace.instructionGroups.get(userB.group).words.get(0), wordB);
        assert.equal(switched.stages.WB.group, trace.frameAt(7).stages.IF.group);
    } finally {
        await trace.close();
    }
});

test('RVT indexes sparse privilege changes and constant blocks before frame lookup', async () => {
    const first = encodeBlock(Array.from({length: 64}, (_, index) =>
        row(index < 20 ? supervisor : index < 52 ? 0 : 3 << 12, 0n, [])));
    const second = encodeBlock([row(0, 0n, []), row(0, 0n, [])]);
    const trace = await openTrace(first, second);
    try {
        await trace.done;
        const samples = [1, 20, 21, 52, 53, 64, 65, 66];
        assert.deepEqual(samples.map(cycle => trace.privilegeAt(cycle)), [1, 1, 0, 0, 3, 3, 0, 0]);
    } finally {
        await trace.close();
    }
});

test('source bundles check instruction words and translate explicit runtime aliases', async () => {
    const source = Buffer.from('int read(void) { return 1; }\n');
    const code = Buffer.alloc(8);
    code.writeUInt32LE(0x00100513, 0);
    code.writeUInt32LE(0x00008067, 4);
    const manifest = Buffer.from(JSON.stringify({
        image: 'example.elf', xlen: 64, sha256: '0'.repeat(64),
        segments: [['0x80000000', 0, code.length]],
        files: [['example.c', code.length, source.length]],
        ranges: [['0x80000000', '0x80000008', [[0, 1, 'read'], [0, 1, 'caller']]]],
        aliases: [['0x3ffffff000', '0x3ffffff008', '0x80000000']]
    }));
    const header = Buffer.alloc(8);
    header.write('RVS1');
    header.writeUInt32LE(manifest.length, 4);
    const blob = new Blob([header, manifest, code, source]);
    const bundle = await readSourceBundle(blob, 64);
    const location = bundle.lookup('0x80000000', '0x00100513');
    assert.deepEqual(location.map(({file, line, name}) => [file.path, line, name]),
        [['example.c', 1, 'read'], ['example.c', 1, 'caller']]);
    assert.equal(await location[0].file.bytes.text(), source.toString());
    assert.equal(bundle.lookup('0x3ffffff004', '0x00008067'), location);
    assert.equal(bundle.lookup('0x3ffffff004', '0x00100513'), null);
    assert.equal(bundle.lookup('0x3ffffff008', '0x00008067'), null);
    await assert.rejects(readSourceBundle(blob, 32), /位宽/);
});
