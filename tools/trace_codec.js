'use strict';

// RVT1 wire format: see docs/trace-format.md.
async function indexRvt(bytes, {signal, onProgress} = {}) {
    const names = ['IF', 'ID', 'EX', 'MEM', 'WB'];
    const states = [null, 'advance', 'waiting', 'held', 'flushed', 'retired', 'trap'];
    const stalls = [null, 'ID', 'EX', 'MEM', 'IRQ'];
    const flushes = [null, 'ID', 'EX', 'MEM', 'WB'];
    const redirects = [null, 'EX', 'control'];
    const csrs = [
        'mstatus', 'sstatus', 'mie', 'mip', 'sie', 'sip', 'mideleg', 'medeleg', 'satp',
        'mtvec', 'mepc', 'mcause', 'mtval', 'mscratch', 'stvec', 'sepc', 'scause', 'stval',
        'sscratch', 'mcounteren', 'scounteren'
    ];
    const stageStart = 11;
    const stageWidth = 14;
    const wbState = stageStart + (names.length - 1) * stageWidth;
    const csrStart = stageStart + names.length * stageWidth;
    const fieldCount = csrStart + csrs.length;
    const modeCount = Math.ceil(fieldCount / 4);
    const blockSize = 4096;
    const eventField = 8;
    const writeField = 9;
    const blocks = [];
    const blockCache = new Map();
    const frameCache = new Map();
    const registerCheckpoint = new Uint32Array(64);
    const instructionMap = new Map();
    const scratch = Array.from({length: 3}, () => new Uint32Array(blockSize * 2));
    let cycleCount = 0;
    let retired = 0;
    let firstPc = 0n;
    let offset = 0;

    function byte() {
        if (offset >= bytes.length) throw new Error('RVT 数据不完整');
        return bytes[offset++];
    }

    if (String.fromCharCode(byte(), byte(), byte(), byte()) !== 'RVT1') {
        throw new Error('不支持的 RVT 轨迹版本');
    }
    const xlen = byte();
    if (xlen !== 32 && xlen !== 64) throw new Error('RVT 的 XLEN 无效');
    const hex = (value, digits) => '0x' + value.toString(16).padStart(digits, '0');
    const word = value => hex(BigInt.asUintN(xlen, value), xlen / 4);
    const wide = (low, high) => high ? BigInt(low) | (BigInt(high) << 32n) : BigInt(low);

    function modeAt(block, field) {
        return (bytes[block.modeOffset + (field >> 2)] >> (2 * (field % 4))) & 3;
    }

    function skipColumn(count) {
        let next = offset;
        for (let row = 0; row < count; row += 1) {
            if (bytes[next++] < 128) continue;
            const limit = next + 9;
            let part = bytes[next++];
            while (part >= 128 && next < limit) part = bytes[next++];
            if (next > bytes.length || part === undefined) throw new Error('RVT 数据不完整');
            if (next === limit && part > 1) throw new Error('RVT 整数超过 64 位');
        }
        offset = next;
    }

    // Keep each word in two unsigned 32-bit lanes. BigInt and hex strings are
    // only needed when presenting a frame or forming a register checkpoint.
    function decodeColumn(block, field, column = new Uint32Array(block.count * 2)) {
        const mode = modeAt(block, field);
        const count = block.count;
        if (mode === 0) return column.fill(0, 0, count * 2);
        let cursor = block.offsets[field];
        let low = 0;
        let high = 0;
        for (let row = 0; row < count; row += 1) {
            let part = bytes[cursor++];
            if (part !== 0) {
                let deltaLow = part & 127;
                let deltaHigh = 0;
                for (let shift = 7; part >= 128; shift += 7) {
                    part = bytes[cursor++];
                    const bits = part & 127;
                    if (shift < 32) {
                        deltaLow |= bits << shift;
                        if (shift === 28) deltaHigh = bits >>> 4;
                    } else {
                        deltaHigh |= bits << (shift - 32);
                    }
                }
                if (mode === 1) {
                    low ^= deltaLow;
                    high ^= deltaHigh;
                } else {
                    const sign = -(deltaLow & 1);
                    const signedLow = ((deltaLow >>> 1) | (deltaHigh << 31)) ^ sign;
                    const signedHigh = (deltaHigh >>> 1) ^ sign;
                    const sum = (low >>> 0) + (signedLow >>> 0);
                    low = sum | 0;
                    high = (high + signedHigh + (sum > 0xffffffff ? 1 : 0)) | 0;
                }
            }
            column[row] = low;
            column[row + count] = high;
        }
        return column;
    }

    function blockIndex(block) {
        const {count} = block;
        block.retiredBefore = retired;
        block.registersBefore = registerCheckpoint.slice();
        block.retired = new Uint16Array(count);
        const writeback = decodeColumn(block, wbState, scratch[0]);
        const events = decodeColumn(block, eventField, scratch[1]);
        const writes = decodeColumn(block, writeField, scratch[2]);
        for (let row = 0; row < count; row += 1) {
            if (events[row + count] || events[row] >>> 18) throw new Error('RVT 帧标记无效');
            if (writeback[row] === 5) {
                retired += 1;
                const rd = events[row] & 31;
                if (rd) {
                    registerCheckpoint[rd] = writes[row];
                    registerCheckpoint[rd + 32] = xlen === 64 ? writes[row + count] : 0;
                }
            }
            block.retired[row] = retired - block.retiredBefore;
        }

        const flags = decodeColumn(block, 2, scratch[0]);
        for (let row = 0; row < count; row += 1) {
            const bits = flags[row];
            if (flags[row + count] || bits >>> 14) throw new Error('RVT 帧标记无效');
            if (((bits >> 2) & 3) >= redirects.length || ((bits >> 6) & 7) >= stalls.length ||
                ((bits >> 9) & 7) >= flushes.length) throw new Error('RVT 控制状态无效');
        }

        for (let index = 0; index < names.length; index += 1) {
            const stage = stageStart + index * stageWidth;
            if (modeAt(block, stage) === 0) continue;
            const state = decodeColumn(block, stage, scratch[0]);
            const pcs = decodeColumn(block, stage + 1, scratch[1]);
            const insns = decodeColumn(block, stage + 2, scratch[2]);
            for (let row = 0; row < count; row += 1) {
                if (state[row + count] || state[row] >= states.length) throw new Error('RVT 流水段状态无效');
                if (!state[row]) continue;
                const high = pcs[row + count];
                const pc = high <= 0x1fffff ? pcs[row] + high * 0x100000000 : wide(pcs[row], high);
                const insn = insns[row];
                const seen = instructionMap.get(pc);
                if (seen === undefined) instructionMap.set(pc, insn);
                else if (seen instanceof Set) seen.add(insn);
                else if (seen !== insn) instructionMap.set(pc, new Set([seen, insn]));
            }
        }
    }

    let lastYield = performance.now();
    while (true) {
        signal?.throwIfAborted();
        const count = byte() | (byte() << 8);
        if (count === 0) break;
        if (count > blockSize) throw new Error('RVT 数据块长度无效');
        const block = {start: cycleCount + 1, count, modeOffset: offset, offsets: new Float64Array(fieldCount)};
        offset += modeCount;
        if (offset > bytes.length) throw new Error('RVT 列标记不完整');
        if (bytes[offset - 1] & 0xf0) throw new Error('RVT 保留列标记无效');
        for (let field = 0; field < fieldCount; field += 1) {
            block.offsets[field] = offset;
            const mode = modeAt(block, field);
            if (mode === 3) throw new Error('RVT 列编码无效');
            if (mode) skipColumn(count);
        }
        if (!blocks.length) {
            const pcs = decodeColumn(block, 0, scratch[0]);
            firstPc = wide(pcs[0], pcs[count]);
        }
        blockIndex(block);
        blocks.push(block);
        cycleCount += count;
        if (performance.now() - lastYield >= 24) {
            onProgress?.(cycleCount);
            await new Promise(resolve => setTimeout(resolve, 0));
            lastYield = performance.now();
        }
    }
    if (offset !== bytes.length) throw new Error('RVT 结束标记后存在多余数据');
    if (!cycleCount) throw new Error('轨迹没有周期记录');
    onProgress?.(cycleCount);

    // Fast rank lookup at any cycle. Blocks carry short, local counts so the
    // global index stays compact even when a long trace retires many instructions.
    const uniformBlocks = blocks.slice(0, -1).every(block => block.count === blockSize);
    function blockAt(cycle) {
        if (cycle < 1 || cycle > cycleCount || !Number.isInteger(cycle)) throw new RangeError('周期超出轨迹范围');
        if (uniformBlocks) return blocks[Math.floor((cycle - 1) / blockSize)];
        let lo = 0;
        let hi = blocks.length;
        while (hi - lo > 1) {
            const mid = Math.floor((lo + hi) / 2);
            if (blocks[mid].start <= cycle) lo = mid;
            else hi = mid;
        }
        return blocks[lo];
    }

    function retiredAt(cycle) {
        if (cycle === 0) return 0;
        const block = blockAt(cycle);
        return block.retiredBefore + block.retired[cycle - block.start];
    }

    function keepRecent(cache, key, value, limit) {
        cache.delete(key);
        cache.set(key, value);
        if (cache.size > limit) cache.delete(cache.keys().next().value);
        return value;
    }

    function blockEntry(block) {
        const entry = blockCache.get(block) ?? {
            block, columns: [], registers: block.registersBefore.slice(), registerThrough: -1
        };
        return keepRecent(blockCache, block, entry, 2);
    }

    function columnAt(entry, field) {
        return entry.columns[field] ??= decodeColumn(entry.block, field);
    }

    function registersAt(cycle) {
        const block = blockAt(cycle);
        const entry = blockEntry(block);
        const row = cycle - block.start;
        if (row < entry.registerThrough) {
            entry.registers.set(block.registersBefore);
            entry.registerThrough = -1;
        }
        const states = columnAt(entry, wbState);
        const events = columnAt(entry, eventField);
        const values = columnAt(entry, writeField);
        for (let index = entry.registerThrough + 1; index <= row; index += 1) {
            const rd = events[index] & 31;
            if (rd && states[index] === 5) {
                entry.registers[rd] = values[index];
                entry.registers[rd + 32] = xlen === 64 ? values[index + block.count] : 0;
            }
        }
        entry.registerThrough = row;
        return Array.from({length: 32}, (_, rd) => wide(entry.registers[rd], entry.registers[rd + 32]));
    }

    function readStage(value, index) {
        const start = stageStart + index * stageWidth;
        const state = Number(value(start));
        if (state === 0) return null;
        const insn = value(start + 2);
        const opcode = insn & 0x7fn;
        const stage = {pc: word(value(start + 1)), insn: hex(insn, 8), state: states[state]};
        const cause = value(start + 3);
        if (cause) {
            stage.cause = Number(cause - 1n);
            stage.tval = word(value(start + 4));
        } else if ((index === 1 && state === 1) || (index === 2 && (state === 1 || state === 2))) {
            stage.rs1_value = word(value(start + 5));
            stage.rs2_value = word(value(start + 6));
            stage.imm = word(value(start + 7));
            const rd = value(start + 8);
            if (rd) stage.rd = Number(rd);
            if (opcode === 0x73n && ((insn >> 12n) & 7n)) stage.csr_addr = hex(value(start + 9), 3);
            if (index === 2) {
                stage.result = word(value(start + 10));
                stage.ex_cycles_left = Number(value(start + 11));
            }
        } else if (((index === 3 && (state === 1 || state === 2)) || index === 4) &&
            (opcode === 3n || opcode === 0x23n || opcode === 0x2fn)) {
            stage.va = word(value(start + 12));
            stage.pa = word(value(start + 13));
        }
        return stage;
    }

    function frameAt(cycle) {
        const cached = frameCache.get(cycle);
        if (cached) return keepRecent(frameCache, cycle, cached, 4);
        const block = blockAt(cycle);
        const entry = blockEntry(block);
        const row = cycle - block.start;
        const value = field => {
            const column = columnAt(entry, field);
            return wide(column[row], column[row + block.count]);
        };

        const pc = word(value(0));
        const flags = Number(value(2));
        const event = Number(value(eventField));
        const stages = {};
        for (const [index, name] of names.entries()) stages[name] = readStage(value, index);
        const rd = event & 31;
        const irq = (event >> 9) & 127;
        const write = stages.WB?.state === 'retired' && rd ? {rd, value: word(value(writeField))} : null;
        let trap;
        if (stages.WB?.state === 'trap') {
            trap = {type: 'trap', code: BigInt(stages.WB.cause), pc: stages.WB.pc};
        } else if (irq) {
            trap = {type: 'interrupt', code: BigInt(irq - 1), pc};
        }

        const redirect = redirects[(flags >> 2) & 3];
        const control = {
            stall: stalls[(flags >> 6) & 7], flush: flushes[(flags >> 9) & 7],
            time: hex(value(3), 16), irq_lines: word(value(4)), csr: {}
        };
        if (xlen === 64) control.tlb_generation = hex(value(5), 16);
        const width = value(7);
        if (width) control.reservation = {pa: word(value(6)), width: Number(width)};
        for (const [index, name] of csrs.entries()) {
            const csrValue = value(csrStart + index);
            if (csrValue) control.csr[name] = word(csrValue);
        }
        const frame = {
            cycle, xlen, pc, next_pc: word(value(1)), retired: block.retiredBefore + block.retired[row],
            priv: (flags >> 12) & 3, redirect, halted: Boolean(flags & 16), irq_draining: Boolean(flags & 32),
            stages, control, write, trap
        };
        return keepRecent(frameCache, cycle, frame, 4);
    }

    const instructions = {
        *[Symbol.iterator]() {
            for (const [pc, variants] of instructionMap) {
                if (variants instanceof Set) {
                    for (const insn of variants) yield [BigInt(pc), insn];
                } else {
                    yield [BigInt(pc), variants];
                }
            }
        }
    };
    return {cycleCount, xlen, firstPc, retiredAt, frameAt, registersAt, instructions};
}

async function readRvtTrace(file, options = {}) {
    let bytes;
    try {
        const stream = file.stream().pipeThrough(new DecompressionStream('gzip'), {signal: options.signal});
        bytes = new Uint8Array(await new Response(stream).arrayBuffer());
    } catch (error) {
        options.signal?.throwIfAborted();
        throw new Error('无法解压 RVT 轨迹，文件格式无效或已损坏', {cause: error});
    }
    return indexRvt(bytes, options);
}
