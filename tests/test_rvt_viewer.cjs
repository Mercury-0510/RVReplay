'use strict';

const assert = require('node:assert/strict');
const {readFileSync} = require('node:fs');
const {join} = require('node:path');
const {test} = require('node:test');
const {runInThisContext} = require('node:vm');
const {gzipSync} = require('node:zlib');

for (const script of ['rvt_page_store.js', 'rvt_reader.js', 'terminal.js', 'source_replay.js']) {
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

test('RVT reports privilege changes in sparse and packed blocks and at block boundaries', async () => {
    const first = encodeBlock(Array.from({length: 64}, (_, index) =>
        row(index < 20 ? supervisor : index < 52 ? 0 : 3 << 12, 0n, [])));
    const second = encodeBlock([row(0, 0n, []), row(0, 0n, [])]);
    const packed = encodeBlock(Array.from({length: 16}, (_, index) => row(index % 2 ? 0 : supervisor, 0n, [])));
    const trace = await openTrace(first, second, packed);
    try {
        await trace.done;
        const samples = [1, 20, 21, 52, 53, 64, 65, 66];
        assert.deepEqual(samples.map(cycle => trace.privilegeAt(cycle)), [1, 1, 0, 0, 3, 3, 0, 0]);
        const changes = [];
        trace.forEachPrivilegeChange((cycle, mode) => changes.push([cycle, mode]));
        assert.deepEqual(changes, [
            [21, 0], [53, 3], [65, 0],
            ...Array.from({length: 16}, (_, index) => [67 + index, 1 - index % 2])
        ]);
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

async function userBundle(image, fingerprint, words) {
    const code = Buffer.alloc(words.length * 4);
    words.forEach((word, index) => code.writeUInt32LE(word, index * 4));
    const manifest = Buffer.from(JSON.stringify({
        image, xlen: 64, sha256: fingerprint.repeat(64),
        segments: [['0x0', 0, code.length]],
        files: [[image + '.c', null, 0]],
        ranges: [['0x0', '0x' + code.length.toString(16), [[0, 1, 'main']]]],
        aliases: []
    }));
    const header = Buffer.alloc(8);
    header.write('RVS1');
    header.writeUInt32LE(manifest.length, 4);
    return readSourceBundle(new Blob([header, manifest, code]), 64);
}

test('user source inference skips shared code and rechecks a reused page-table root', async () => {
    const root = sv39 | 0x120n;
    const group = 0x121;
    const shared = 0x00000013;
    const wordA = 0x00100513;
    const wordB = 0x00200513;
    const [a, b] = await Promise.all([
        userBundle('a', 'a', [shared, wordA]), userBundle('b', 'b', [shared, wordB])
    ]);
    const trace = await openTrace(encodeBlock([
        row(supervisor, root, []),
        row(0, root, [[ifState, [1, 0, shared]]])
    ]), encodeBlock([
        row(0, root, [[ifState, [1, 4, wordA]]]),
        row(supervisor, root, [[ifState, [1, 4, wordB]]]),
        row(0, root, [[ifState, [1, 0, shared]]]),
        row(supervisor, root, []),
        row(0, root, [[ifState, [1, 0, shared]]]),
        row(0, root, [[ifState, [1, 4, wordB]]])
    ]));
    try {
        const resolve = await matchUserSourceBundles(trace, [a, b]);
        assert.equal(resolve({cycle: 2}, {group}).bundle, a);
        assert.equal(resolve({cycle: 3}, {group}).bundle, a);
        assert.equal(resolve({cycle: 4}, {group}), null);
        assert.equal(resolve({cycle: 5}, {group}), null);
        assert.equal(resolve({cycle: 8}, {group}).bundle, b);
    } finally {
        await trace.close();
    }
});

test('explicit user source epochs select relocated modules and validate instruction words', async () => {
    const wordA = 0x00100513;
    const wordB = 0x00200513;
    const [a, b] = await Promise.all([
        userBundle('a', 'a', [wordA]), userBundle('b', 'b', [wordB])
    ]);
    const bundles = new Map([[a.fingerprint, a], [b.fingerprint, b]]);
    const segment = (start, end, bundle) => ({start, end, link: '0x0', sha256: bundle.fingerprint});
    const first = {root: '0x120000', from: 2, to: 4, segments: [
        segment('0x10004', '0x10008', b), segment('0x10000', '0x10004', a)
    ]};
    const second = {root: first.root, from: 4, to: 6, segments: [segment('0x10000', '0x10004', b)]};
    const file = epochs => new Blob([JSON.stringify({version: 1, epochs})]);
    const resolve = await readUserSourceMappings(file([second, first]), 64, bundles);
    const group = 0x121;
    assert.equal(resolve({cycle: 1}, {group, pc: '0x10000'}), null);
    assert.equal(resolve({cycle: 2}, {group, pc: '0x10000'}).bundle, a);
    assert.equal(resolve({cycle: 2}, {group, pc: '0x10004'}).bundle, b);
    assert.equal(resolve({cycle: 4}, {group, pc: '0x10004'}), null);
    const pc = '0x10000';
    const mapping = resolve({cycle: 4}, {group, pc});
    const linked = mapping.link + BigInt(pc) - mapping.start;
    assert.equal(mapping.bundle.lookupLinked(linked, wordB)[0].file.path, 'b.c');
    assert.equal(mapping.bundle.lookupLinked(linked, wordA), null);
    await assert.rejects(readUserSourceMappings(file([first, {...second, from: 3}]), 64, bundles), /映射无效/);
});

test('UART replay skips divisor accesses and rewinds across blocks', async () => {
    const uart = 0x10000000;
    const store = (byte, offset = 0) => row(0, 0n, [
        [wbState, [5, 0, 0x23]], [wbState + 13, [uart + offset]], [8, [32, 0, byte]]
    ]);
    const load = byte => row(0, 0n, [
        [wbState, [5, 0, 0x83]], [wbState + 13, [uart]], [8, [1, byte]]
    ]);
    const trace = await openTrace(encodeBlock([store(128, 3)]),
        encodeBlock([store(1), load(1), store(0, 3), store(65), load(0), load(113)]));
    await trace.done;
    const replay = createTerminalReplay(trace.uartEvents);
    assert.deepEqual(replay.seek(7), {output: 'A', cursor: 1, input: 'q'});
    assert.deepEqual(replay.seek(4), {output: '', cursor: 0, input: ''});
    assert.deepEqual(replay.seek(5), {output: 'A', cursor: 1, input: ''});
    assert.equal(replay.seek(6), null);
    await trace.close();
});

test('UART screen handles UTF-8, cursor home, overwrite and clear', () => {
    const events = Array.from(Buffer.from('abc\r\n中文\x1b[HX\bY\x1b[2J'), (byte, i) => ({cycle: i + 1, byte}));
    const replay = createTerminalReplay(events);
    assert.equal(replay.seek(events.length - 4).output, 'Ybc\n中文');
    assert.equal(replay.seek(events.length).output, '');
});

test('UART cursor follows edits, home, tabs and rewind independently of output length', () => {
    const events = Array.from(Buffer.from('abc\rX\n12\b\x1b[H\t'), (byte, i) => ({cycle: i + 1, byte}));
    const replay = createTerminalReplay(events);
    assert.equal(replay.seek(4).cursor, 0);
    assert.equal(replay.seek(5).cursor, 1);
    assert.equal(replay.seek(9).cursor, 5);
    assert.equal(replay.seek(12).cursor, 0);
    assert.equal(replay.seek(13).cursor, 8);
    assert.equal(replay.seek(6).cursor, 4);
});

test('logical call stack tracks calls, returns, trap boundaries and block rewinds', async () => {
    const eventField = 8;
    const call = 0x000000ef;          // jal ra, ...
    const callIndirect = 0x000080e7;  // jalr ra, 0(ra)
    const ret = 0x00008067;
    const mret = 0x30200073;
    const sret = 0x10200073;
    const ecall = 0x00000073;
    const nop = 0x00000013;
    const stackRow = (state, pc, insn, event = 0) => row(supervisor, 0n, [
        [wbState, [state, pc, insn]],
        ...(event ? [[eventField, [event]]] : [])
    ]);
    const trace = await openTrace(
        encodeBlock([
            stackRow(5, 0x80000000, call),          // 1: 调用，进入第一层
            stackRow(5, 0x80000010, nop),           // 2
            stackRow(5, 0x80000014, callIndirect),  // 3: 嵌套调用
            stackRow(5, 0x80000020, nop)            // 4
        ]),
        encodeBlock([
            stackRow(5, 0x80000024, ret),           // 5: 返回
            stackRow(5, 0x80000028, mret),          // 6: 启动路径 mret，进入新帧
            stackRow(5, 0x80000040, sret),          // 7: 无陷阱边界的 sret，重置根帧
            stackRow(6, 0x80000044, ecall),         // 8: 异常陷阱
            stackRow(5, 0x80001000, nop),           // 9: 陷阱处理代码
            stackRow(5, 0x80001004, sret)           // 10: 退出陷阱
        ]),
        encodeBlock([
            stackRow(5, 0x80000050, nop),           // 11
            stackRow(5, 0x80000054, nop, 1 << 9),   // 12: 中断事件
            stackRow(5, 0x80002000, nop),           // 13
            stackRow(5, 0x80002004, mret)           // 14
        ])
    );
    try {
        await trace.done;
        await trace.prepare(14);
        const frames = cycle => trace.callStackAt(cycle).frames;
        assert.deepEqual(frames(2).map(frame => frame.site.pc),
            ['0x0000000080000000', '0x0000000080000010']);
        assert.deepEqual(frames(4).map(frame => frame.site.pc),
            ['0x0000000080000000', '0x0000000080000014', '0x0000000080000020']);
        assert.equal(frames(4)[2].entry.kind, 'call');

        // 读取器跨越数据块时从块的起始调用栈继续，回退时重放当前块。
        assert.deepEqual(frames(5).map(frame => frame.site.pc),
            ['0x0000000080000000', '0x0000000080000024']);
        assert.deepEqual(frames(6).map(frame => frame.site.pc),
            ['0x0000000080000000', '0x0000000080000028', '0x0000000080000028']);
        assert.equal(frames(6)[2].entry.kind, 'mret');
        assert.deepEqual(frames(4).map(frame => frame.site.pc),
            ['0x0000000080000000', '0x0000000080000014', '0x0000000080000020']);

        assert.deepEqual(frames(7).map(frame => frame.site.pc), ['0x0000000080000040']);
        assert.deepEqual(frames(9).map(frame => frame.site.pc),
            ['0x0000000080000044', '0x0000000080001000']);
        assert.equal(frames(9)[1].entry.kind, 'trap');
        assert.equal(frames(9)[1].entry.site.pc, '0x0000000080000044');
        assert.deepEqual(frames(10).map(frame => frame.site.pc), ['0x0000000080001004']);

        assert.deepEqual(frames(12).map(frame => frame.site.pc),
            ['0x0000000080000054', '0x0000000080000054']);
        assert.equal(frames(12)[1].entry.kind, 'trap');
        assert.deepEqual(frames(13).map(frame => frame.site.pc),
            ['0x0000000080000054', '0x0000000080002000']);
        assert.deepEqual(frames(14).map(frame => frame.site.pc), ['0x0000000080002004']);
    } finally {
        await trace.close();
    }
});

test('logical call stack records the privilege of each active frame', async () => {
    const eventField = 8;
    const call = 0x000000ef;
    const ecall = 0x00000073;
    const mret = 0x30200073;
    const sret = 0x10200073;
    const nop = 0x00000013;
    const userFlags = 0;
    const machineFlags = 3 | (3 << 12);
    const trapToSupervisor = 1 << 12;
    const sretToUser = 1;
    const stackRow = (flags, state, pc, insn) => row(flags, 0n, [[wbState, [state, pc, insn]]]);
    const trace = await openTrace(encodeBlock([
        stackRow(userFlags, 5, 0x1000, call),            // 1: U 模式调用
        stackRow(userFlags, 5, 0x1004, nop),             // 2
        stackRow(trapToSupervisor, 6, 0x1008, ecall),    // 3: U → S 陷阱
        stackRow(supervisor, 5, 0x80001000, nop),        // 4: S 模式处理代码
        stackRow(sretToUser, 5, 0x80001004, sret),       // 5: 返回 U 模式
        stackRow(userFlags, 5, 0x100c, 0x00008067),      // 6: U 模式返回，退出用户帧
        stackRow(machineFlags, 5, 0x80000000, call),     // 7: M 模式调用
        stackRow(3 | (1 << 12), 5, 0x80000004, mret)     // 8: M → S mret
    ]));
    try {
        await trace.done;
        await trace.prepare(8);
        const privileges = cycle => trace.callStackAt(cycle).frames.map(frame => frame.priv);
        assert.deepEqual(privileges(2), [0, 0]);
        assert.deepEqual(privileges(3), [0, 0, 1]);
        assert.deepEqual(privileges(4), [0, 0, 1]);
        assert.deepEqual(privileges(5), [0, 0]);
        assert.deepEqual(privileges(6), [0]);
        assert.deepEqual(privileges(7), [3, 3]);
        assert.deepEqual(privileges(8), [3, 3, 1]);
    } finally {
        await trace.close();
    }
});

test('call stack top frame shows the fetched instruction while a new frame has not retired', async () => {
    const call = 0x000000ef;
    const ret = 0x00008067;
    const nop = 0x00000013;
    const stackRow = (ifPc, ifInsn, wbPc, wbInsn) => row(supervisor, 0n, [
        [ifState, [1, ifPc, ifInsn]],
        ...(wbInsn === undefined ? [] : [[wbState, [5, wbPc, wbInsn]]])
    ]);
    const trace = await openTrace(
        encodeBlock([stackRow(0x2000, nop, 0x1000, call)]),  // 1: 调用退休，取指已在被调函数
        encodeBlock([
            stackRow(0x2004, nop),                         // 2: 尚无退休指令
            stackRow(0x2008, nop, 0x2000, nop),            // 3: 被调函数首条指令退休
            stackRow(0x1004, nop, 0x2004, ret),            // 4: 返回退休，取指回到调用者
            stackRow(0x1008, nop),                         // 5: 尚无退休指令
            stackRow(0x100c, nop, 0x1004, nop)             // 6: 调用者继续退休
        ])
    );
    try {
        await trace.done;
        await trace.prepare(6);
        const sites = cycle => trace.callStackAt(cycle).frames.map(frame => frame.site?.pc);
        assert.deepEqual(sites(1), ['0x0000000000001000', '0x0000000000002000']);
        assert.deepEqual(sites(2), ['0x0000000000001000', '0x0000000000002004']);
        assert.deepEqual(sites(3), ['0x0000000000001000', '0x0000000000002000']);
        assert.deepEqual(sites(4), ['0x0000000000001004']);
        assert.deepEqual(sites(5), ['0x0000000000001008']);
        assert.deepEqual(sites(6), ['0x0000000000001004']);
    } finally {
        await trace.close();
    }
});
