'use strict';

// RVT stores columnar cycle records in a gzip stream.
function rvtBufferedInput(read, capacity) {
    const input = {bytes: new Uint8Array(capacity), offset: 0, end: 0, done: false};
    let pending;
    let pendingOffset = 0;
    input.ensure = async size => {
        if (input.offset + size > capacity) {
            input.bytes.copyWithin(0, input.offset, input.end);
            input.end -= input.offset;
            input.offset = 0;
        }
        while (input.end - input.offset < size && !input.done) {
            if (!pending) {
                const chunk = await read();
                input.done = chunk.done;
                if (input.done) break;
                pending = chunk.value;
                pendingOffset = 0;
            }
            const count = Math.min(pending.length - pendingOffset, capacity - input.end);
            input.bytes.set(pending.subarray(pendingOffset, pendingOffset + count), input.end);
            input.end += count;
            pendingOffset += count;
            if (pendingOffset === pending.length) pending = undefined;
        }
        return input.end - input.offset >= size;
    };
    return input;
}

function rvtBitCount(value) {
    value -= (value >>> 1) & 0x55555555;
    value = (value & 0x33333333) + ((value >>> 2) & 0x33333333);
    return (((value + (value >>> 4)) & 0x0f0f0f0f) * 0x01010101) >>> 24;
}

function rvtLowerBound(items, target) {
    let lo = 0;
    let hi = items.length;
    while (lo < hi) {
        const mid = (lo + hi) >>> 1;
        if (items[mid] < target) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

function rvtIndexRows(rows, count, blockRows) {
    const words = Math.ceil(blockRows / 32);
    if (count <= words * 3) return rows.slice(0, count);

    // A bitmap and local rank checkpoints cost less for dense blocks.
    const bits = new Uint32Array(words);
    const prefix = new Uint16Array(words);
    for (let i = 0; i < count; i += 1) bits[rows[i] >>> 5] |= 1 << (rows[i] & 31);
    for (let i = 1; i < words; i += 1) prefix[i] = prefix[i - 1] + rvtBitCount(bits[i - 1]);
    return {bits, prefix};
}

function rvtRowRank(index, row) {
    if (index instanceof Uint16Array) return rvtLowerBound(index, row + 1);
    const word = row >>> 5;
    const mask = 0xffffffff >>> (31 - (row & 31));
    return index.prefix[word] + rvtBitCount(index.bits[word] & mask);
}

const rvtBranchEntries = 256;

function rvtBranchIndex(pc) {
    return (pc >>> 2) & (rvtBranchEntries - 1);
}

function rvtPackBranchCounter(pc, value) {
    // Zero represents the reset state before the first branch retires.
    return ((rvtBranchIndex(pc) + 1) << 2) | (value & 3);
}

function rvtSetBranchCounter(table, pc, value) {
    const index = rvtBranchIndex(pc);
    const offset = index >>> 2;
    const shift = (index & 3) << 1;
    table[offset] = (table[offset] & ~(3 << shift)) | ((value & 3) << shift);
}

const rvtUnknownGroup = 'unknown';

function rvtAddressSpace(priv, satpLow, satpHigh) {
    const mode = satpHigh >>> 28;
    if (priv === 3 || mode === 0) return 0;
    if (mode !== 8 || (priv !== 0 && priv !== 1)) return rvtUnknownGroup;
    // The simulator supports Sv39 with ASIDLEN=0. Reserve zero for direct addressing.
    return (satpHigh & 0xfff) * 0x100000000 + satpLow + 1;
}

function rvtPcKey(pc) {
    return pc <= Number.MAX_SAFE_INTEGER ? Number(pc) : pc;
}

function rvtCollectInstruction(words, pc, insn) {
    const seen = words.get(pc);
    if (seen === insn || seen instanceof Set && seen.has(insn)) return false;
    if (seen === undefined) words.set(pc, insn);
    else if (seen instanceof Set) seen.add(insn);
    else words.set(pc, new Set([seen, insn]));
    return true;
}

function rvtHasInstruction(words, pc, insn) {
    const seen = words?.get(pc);
    return seen === insn || seen instanceof Set && seen.has(insn);
}

function rvtYieldToHost() {
    const scheduler = globalThis.scheduler;
    if (scheduler && typeof scheduler.yield === 'function')
        return scheduler.yield();
    if (typeof MessageChannel === 'function') {
        return new Promise(resolve => {
            const channel = new MessageChannel();
            channel.port1.onmessage = () => {
                channel.port1.close();
                channel.port2.close();
                resolve();
            };
            channel.port2.postMessage(null);
        });
    }
    return new Promise(resolve => setTimeout(resolve, 0));
}

async function readRvtTrace(file, {signal, onProgress} = {}) {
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
    const satpField = csrStart + csrs.indexOf('satp');
    const exPredictedField = csrStart + csrs.length;
    const exActualField = exPredictedField + 1;
    const modeCount = Math.ceil((exActualField + 1) / 4);
    const blockSize = 4096;
    const blockHeaderSize = 2 + modeCount;
    const maxBlockSize = blockHeaderSize + blockSize * (exActualField + 1) * 10;
    const pageLimit = 1024 * 1024;
    const pageCacheLimit = 32;
    const blockCacheLimit = 8;
    const frameCacheLimit = 16;
    const privilegeShift = 12;
    const eventField = 8;
    const writeField = 9;
    const predictionModes = ['none', 'static', '1bit', '2bit'];
    const exResolved = 1 << 14;
    const exTaken = 1 << 15;
    const exMiss = 1 << 16;
    const ifFlow = 1 << 21;
    const wbBranch = 1 << 18;
    const wbMiss = 1 << 19;
    const wbTaken = 1 << 20;
    const ifCounterShift = 17;
    const exCounterShift = 19;
    const wbCounterShift = 23;
    const blocks = [];
    const blockCache = new Map();
    const frameCache = new Map();
    // Persistent, hash-consed logical call stack. Each node describes one frame
    // pushed by a call, trap, or mret entry; zero is the empty stack.
    const stackNodes = [{parent: 0, kind: 'root', pcLow: 0, pcHigh: 0, insn: 0, priv: 0}];
    const stackNodeIndex = new Map();

    function internStackNode(parent, kind, pcLow, pcHigh, insn, priv) {
        const key = parent + ':' + kind + ':' + pcLow + ':' + pcHigh + ':' + insn + ':' + priv;
        let id = stackNodeIndex.get(key);
        if (id === undefined) {
            id = stackNodes.length;
            stackNodes.push({parent, kind, pcLow, pcHigh, insn, priv});
            stackNodeIndex.set(key, id);
        }
        return id;
    }

    function stackControlEvent(insn) {
        if (insn === 0x00008067) return 'ret';
        if (insn === 0x30200073) return 'mret';
        if (insn === 0x10200073) return 'sret';
        const opcode = insn & 0x7f;
        const rd = (insn >>> 7) & 31;
        if (opcode === 0x6f) return rd === 1 || rd === 5 ? 'call' : null;
        if (opcode === 0x67 && ((insn >>> 12) & 7) === 0 && (rd === 1 || rd === 5))
            return 'call';
        return null;
    }

    function leaveTrapNode(node) {
        for (let current = node; current; current = stackNodes[current].parent) {
            if (stackNodes[current].kind === 'trap') return stackNodes[current].parent;
        }
        return null;
    }

    function applyStackRow(state, writeback, event, pcLow, pcHigh, insn, startPriv, endPriv) {
        let rowEvent = null;
        if (writeback === 5) {
            state.hasLast = true;
            state.lastPcLow = pcLow;
            state.lastPcHigh = pcHigh;
            state.lastInsn = insn;
            state.lastPriv = startPriv;
            state.topStale = false;
            const action = stackControlEvent(insn);
            if (action === 'call') {
                state.node = internStackNode(state.node, 'call', pcLow, pcHigh, insn, startPriv);
                state.topStale = true;
                rowEvent = 'call';
            } else if (action === 'ret') {
                const top = state.node && stackNodes[state.node];
                if (top && (top.kind === 'call' || top.kind === 'mret'))
                    state.node = top.parent;
                state.topStale = true;
                rowEvent = 'ret';
            } else if (action === 'mret' || action === 'sret') {
                const outer = leaveTrapNode(state.node);
                if (outer !== null) state.node = outer;
                else if (action === 'mret')
                    state.node = internStackNode(state.node, 'mret', pcLow, pcHigh, insn, startPriv);
                else
                    state.node = 0;
                state.topStale = true;
                rowEvent = action;
            }
        }
        if (writeback === 6) {
            state.node = internStackNode(state.node, 'trap', pcLow, pcHigh, insn, startPriv);
            state.topStale = true;
            rowEvent = 'trap';
        } else if ((event >>> 9) & 127) {
            const trapLow = state.hasLast ? state.lastPcLow : pcLow;
            const trapHigh = state.hasLast ? state.lastPcHigh : pcHigh;
            const trapInsn = state.hasLast ? state.lastInsn : insn;
            const trapPriv = state.hasLast ? state.lastPriv : startPriv;
            state.node = internStackNode(state.node, 'trap', trapLow, trapHigh, trapInsn, trapPriv);
            state.topStale = true;
            rowEvent = 'trap';
        }
        state.currentPriv = endPriv;
        return rowEvent;
    }

    function stackSite(pcLow, pcHigh, insn) {
        return {pc: word(wide(pcLow, pcHigh)), insn: hex(insn, 8)};
    }
    const pageCache = new Map();
    const instructionGroups = new Map();
    let instructionCount = 0;
    const lifetime = new AbortController();
    let store;
    let reader;
    let cleanup;
    let cycleCount = 0;
    let bytesRead = 0;
    let byteProgress = false;
    let firstPc = 0n;
    let xlen;
    let branchPrediction = null;
    let dynamicPrediction = false;
    let fieldCount = exPredictedField;
    let readQueue = Promise.resolve();

    function close() {
        if (cleanup) return cleanup;
        lifetime.abort();
        signal?.removeEventListener('abort', close);
        pageCache.clear();
        blockCache.clear();
        frameCache.clear();
        cleanup = store?.close() ?? Promise.resolve();
        return cleanup;
    }

    signal?.throwIfAborted();
    signal?.addEventListener('abort', close, {once: true});
    try {
        store = await createRvtPageStore({signal: lifetime.signal});
        lifetime.signal.throwIfAborted();
        let stream = file.stream();
        if (onProgress && typeof TransformStream === 'function') {
            byteProgress = true;
            let lastReport = 0;
            stream = stream.pipeThrough(new TransformStream({
                transform(chunk, controller) {
                    bytesRead += chunk.byteLength;
                    const now = performance.now();
                    if (now - lastReport >= 100) {
                        lastReport = now;
                        onProgress(cycleCount, bytesRead);
                    }
                    controller.enqueue(chunk);
                },
                flush() { onProgress(cycleCount, bytesRead); }
            }));
        }
        reader = stream.pipeThrough(new DecompressionStream('gzip'), {signal: lifetime.signal}).getReader();
    } catch (error) {
        await close();
        throw error;
    }

    const hex = (value, digits) => '0x' + value.toString(16).padStart(digits, '0');
    const word = value => hex(BigInt.asUintN(xlen, value), xlen / 4);
    const wide = (low, high) => high ? BigInt(low) | (BigInt(high) << 32n) : BigInt(low);

    function getInstructionGroup(id) {
        let group = instructionGroups.get(id);
        if (!group) {
            group = {id, words: new Map(), count: 0};
            instructionGroups.set(id, group);
        }
        return group;
    }

    function collectInstruction(group, pc, insn) {
        if (!rvtCollectInstruction(group.words, pc, insn)) return;
        group.count += 1;
        instructionCount += 1;
    }

    function modeAt(bytes, base, field) {
        return (bytes[base + 2 + (field >> 2)] >> (2 * (field % 4))) & 3;
    }

    function skipColumn(input, count) {
        const {bytes, end} = input;
        let next = input.offset;
        for (let row = 0; row < count; row += 1) {
            if (bytes[next++] < 128) continue;
            const limit = next + 9;
            let part = bytes[next++];
            while (part >= 128 && next < limit) part = bytes[next++];
            if (next === limit && part > 1) throw new Error('RVT 整数超过 64 位');
        }
        if (next > end) throw new Error('RVT 数据不完整');
        input.offset = next;
    }

    // Keep each word in two unsigned 32-bit lanes. BigInt and hex strings are
    // only needed when presenting a frame or forming a register checkpoint.
    function decodeColumn(bytes, base, block, field, column = new Uint32Array(block.count * 2)) {
        const mode = modeAt(bytes, base, field);
        const count = block.count;
        if (mode === 0) return column.fill(0, 0, count * 2);
        let cursor = base + block.offsets[field];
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

    const uartEvents = [];
    let divisorLatch = false;

    function indexUart(bytes, base, block, scratch, states, events, writes) {
        const addressField = wbState + 13;
        if (!modeAt(bytes, base, addressField)) return;
        const addresses = decodeColumn(bytes, base, block, addressField, scratch[3]);
        let stores, instructions;
        for (let i = 0; i < block.count; i++) {
            const offset = addresses[i] - 0x10000000;
            if ((offset !== 0 && offset !== 3) || addresses[i + block.count] || states[i] !== 5) continue;
            const cycle = block.start + i;
            if ((events[i] >>> 5) & 15) {
                stores ??= decodeColumn(bytes, base, block, 10, scratch[4]);
                const byte = stores[i] & 255;
                if (offset === 3) divisorLatch = Boolean(byte & 128);
                else if (!divisorLatch) uartEvents.push({cycle, byte, input: false});
            } else if (!offset && !divisorLatch && (events[i] & 31)) {
                instructions ??= decodeColumn(bytes, base, block, wbState + 2, scratch[5]);
                const byte = writes[i] & 255;
                // Empty RX reads also return zero.
                if (byte && (instructions[i] & 127) === 3) uartEvents.push({cycle, byte, input: true});
            }
        }
    }

    function blockIndex(bytes, base, block, indexState) {
        const {count} = block;
        const {registerCheckpoint, scratch, branchRows, wbMissRows, branchUpdates, privilegeRows} = indexState;
        const predicts = branchPrediction !== null;
        let retired = indexState.retired;
        let branches = 0;
        let wbMisses = 0;
        block.retiredBefore = retired;
        block.registersBefore = registerCheckpoint.slice();
        block.retiredWords = new Uint32Array(Math.ceil(count / 32));
        block.retiredPrefix = new Uint16Array(block.retiredWords.length);
        block.stackBefore = indexState.stackNode;
        block.hasRetiredBefore = indexState.stackHasLast;
        block.lastPcLow = indexState.stackLastPcLow;
        block.lastPcHigh = indexState.stackLastPcHigh;
        block.lastInsn = indexState.stackLastInsn;
        block.lastPriv = indexState.stackLastPriv;
        block.topStaleBefore = indexState.stackTopStale;
        const writeback = decodeColumn(bytes, base, block, wbState, scratch[0]);
        const events = decodeColumn(bytes, base, block, eventField, scratch[1]);
        const writes = decodeColumn(bytes, base, block, writeField, scratch[2]);
        const wbPcs = decodeColumn(bytes, base, block, wbState + 1, scratch[6]);
        const wbInsns = decodeColumn(bytes, base, block, wbState + 2, scratch[7]);
        const flags = decodeColumn(bytes, base, block, 2, scratch[8]);
        const stackState = {
            node: indexState.stackNode, hasLast: indexState.stackHasLast,
            lastPcLow: indexState.stackLastPcLow, lastPcHigh: indexState.stackLastPcHigh,
            lastInsn: indexState.stackLastInsn, lastPriv: indexState.stackLastPriv,
            currentPriv: indexState.stackCurrentPriv, topStale: indexState.stackTopStale
        };
        for (let row = 0; row < count; row += 1) {
            const event = events[row];
            if (events[row + count] || event >>> (predicts ? 25 : 18)) throw new Error('RVT 帧标记无效');
            if (writeback[row + count] || writeback[row] >= states.length) throw new Error('RVT 流水段状态无效');
            if (event & wbBranch) {
                if (writeback[row] !== 5) throw new Error('RVT 分支退休状态无效');
                if (dynamicPrediction) branchUpdates[branches] = (event >>> wbCounterShift) & 3;
                branchRows[branches++] = row;
                if (event & wbMiss) wbMissRows[wbMisses++] = row;
            } else if (event >>> 18) {
                throw new Error('RVT 分支退休状态无效');
            }
            if ((row & 31) === 0) block.retiredPrefix[row >>> 5] = retired - block.retiredBefore;
            if (writeback[row] === 5) {
                retired += 1;
                block.retiredWords[row >>> 5] |= 1 << (row & 31);
                const rd = event & 31;
                if (rd) {
                    registerCheckpoint[rd] = writes[row];
                    registerCheckpoint[rd + 32] = xlen === 64 ? writes[row + count] : 0;
                }
            }
            applyStackRow(stackState, writeback[row], event,
                wbPcs[row], wbPcs[row + count], wbInsns[row] >>> 0,
                flags[row] & 3, (flags[row] >> privilegeShift) & 3);
        }
        indexState.stackNode = stackState.node;
        indexState.stackHasLast = stackState.hasLast;
        indexState.stackLastPcLow = stackState.lastPcLow;
        indexState.stackLastPcHigh = stackState.lastPcHigh;
        indexState.stackLastInsn = stackState.lastInsn;
        indexState.stackLastPriv = stackState.lastPriv;
        indexState.stackCurrentPriv = stackState.currentPriv;
        indexState.stackTopStale = stackState.topStale;
        indexUart(bytes, base, block, scratch, writeback, events, writes);
        indexState.retired = retired;

        let privilege = (flags[0] >> privilegeShift) & 3;
        let privilegeChanges = 0;
        block.firstPrivilege = privilege;
        for (let row = 0; row < count; row += 1) {
            const bits = flags[row];
            if (flags[row + count] || bits >>> (predicts ? 22 : 14)) throw new Error('RVT 帧标记无效');
            if (((bits >> 2) & 3) >= redirects.length || ((bits >> 6) & 7) >= stalls.length ||
                ((bits >> 9) & 7) >= flushes.length) throw new Error('RVT 控制状态无效');
            if ((bits & exMiss) && !(bits & exResolved)) throw new Error('RVT 分支判定状态无效');
            const current = (bits >> privilegeShift) & 3;
            if (current !== privilege) {
                privilegeRows[privilegeChanges++] = (row << 2) | current;
                privilege = current;
            }
        }
        if (privilegeChanges) {
            // Changing rows are usually sparse. Use two bits per cycle when that is smaller.
            const packedBytes = Math.ceil(count / 4);
            if (privilegeChanges * 2 <= packedBytes) {
                block.privileges = privilegeRows.slice(0, privilegeChanges);
            } else {
                const packed = new Uint8Array(packedBytes);
                for (let row = 0; row < count; row += 1) {
                    packed[row >>> 2] |= ((flags[row] >> privilegeShift) & 3) << ((row & 3) * 2);
                }
                block.privileges = packed;
            }
        }
        if ((flags[0] & 3) === 0 || block.firstPrivilege === 0 ||
            (privilegeChanges && privilegeRows.subarray(0, privilegeChanges).some(value => (value & 3) === 0))) {
            block.hasUser = true;
        }
        if (predicts) {
            block.branchesBefore = indexState.branches;
            block.missesBefore = indexState.misses;
            if (branches) block.branchRows = rvtIndexRows(branchRows, branches, count);
            if (wbMisses) block.wbMissRows = rvtIndexRows(wbMissRows, wbMisses, count);
            indexState.branches += branches;
            indexState.misses += wbMisses;
        }

        const lastRetiredBranch = dynamicPrediction && branches ? branchRows[branches - 1] : -1;
        if (dynamicPrediction) {
            block.branchCounterBefore = indexState.branchCounter;
            block.branchTableBefore = indexState.branchTable;
        }
        if (lastRetiredBranch >= 0) {
            const pcs = decodeColumn(bytes, base, block, wbState + 1, scratch[0]);
            indexState.branchCounter = rvtPackBranchCounter(pcs[lastRetiredBranch], branchUpdates[branches - 1]);
            const table = block.branchTableBefore.slice();
            for (let i = 0; i < branches; i += 1) {
                rvtSetBranchCounter(table, pcs[branchRows[i]], branchUpdates[i]);
            }
            indexState.branchTable = table;
        }
        const satp = xlen === 64 && modeAt(bytes, base, satpField)
            ? decodeColumn(bytes, base, block, satpField, scratch[4]) : null;
        block.satpBeforeLow = indexState.satpLow;
        block.satpBeforeHigh = indexState.satpHigh;
        indexState.satpLow = satp ? satp[count - 1] : 0;
        indexState.satpHigh = satp ? satp[2 * count - 1] : 0;
        if (modeAt(bytes, base, stageStart) === 0) return;
        const state = decodeColumn(bytes, base, block, stageStart, scratch[0]);
        const pcs = decodeColumn(bytes, base, block, stageStart + 1, scratch[1]);
        const insns = decodeColumn(bytes, base, block, stageStart + 2, scratch[2]);
        const causes = modeAt(bytes, base, stageStart + 3)
            ? decodeColumn(bytes, base, block, stageStart + 3, scratch[5]) : null;
        let group;
        for (let row = 0; row < count; row += 1) {
            if (state[row + count] || state[row] >= states.length) throw new Error('RVT 流水段状态无效');
            if (state[row] !== 1 || causes?.[row]) continue;
            const high = pcs[row + count];
            const pc = high <= 0x1fffff ? pcs[row] + high * 0x100000000 : wide(pcs[row], high);
            const space = satp ? rvtAddressSpace(flags[row] & 3, satp[row], satp[row + count]) : 0;
            if (group?.id !== space) group = getInstructionGroup(space);
            collectInstruction(group, pc, insns[row]);
        }
    }

    let openFirstPage;
    let failBeforeOpen;
    const firstPage = new Promise((resolve, reject) => {
        openFirstPage = resolve;
        failBeforeOpen = reject;
    });

    async function index() {
        const input = rvtBufferedInput(async () => {
            try {
                return await reader.read();
            } catch (error) {
                lifetime.signal.throwIfAborted();
                throw new Error('RVT gzip 数据损坏或未完整保存', {cause: error});
            }
        }, 2 * maxBlockSize);
        const {bytes} = input;
        if (!await input.ensure(5)) throw new Error('RVT 文件头不完整');
        const version = String.fromCharCode(...bytes.subarray(0, 4));
        if (version !== 'RVT1' && version !== 'RVT2') {
            throw new Error('不支持的 RVT 轨迹版本');
        }
        xlen = bytes[4];
        if (xlen !== 32 && xlen !== 64) throw new Error('RVT 的 XLEN 无效');
        input.offset = 5;
        if (version === 'RVT2') {
            if (!await input.ensure(1)) throw new Error('RVT 分支预测配置不完整');
            branchPrediction = predictionModes[bytes[input.offset++]];
            if (!branchPrediction) throw new Error('RVT 分支预测配置无效');
            dynamicPrediction = branchPrediction === '1bit' || branchPrediction === '2bit';
            fieldCount = exActualField + 1;
        }

        const indexState = {
            retired: 0,
            branches: 0,
            misses: 0,
            branchCounter: 0,
            satpLow: 0,
            satpHigh: 0,
            // Four two-bit predictor entries fit in each checkpoint byte.
            branchTable: dynamicPrediction ? new Uint8Array(rvtBranchEntries / 4) : null,
            branchUpdates: dynamicPrediction ? new Uint8Array(blockSize) : null,
            branchRows: new Uint16Array(blockSize),
            wbMissRows: new Uint16Array(blockSize),
            privilegeRows: new Uint16Array(blockSize),
            registerCheckpoint: new Uint32Array(64),
            stackNode: 0,
            stackHasLast: false,
            stackLastPcLow: 0,
            stackLastPcHigh: 0,
            stackLastInsn: 0,
            stackLastPriv: 0,
            stackCurrentPriv: 0,
            stackTopStale: true,
            scratch: Array.from({length: 9}, () => new Uint32Array(blockSize * 2))
        };
        let indexedCycles = 0;
        let pageId = 0;
        let pageSize = 0;
        let pageBlocks = 0;
        let pageBuffer = null;

        async function publishPage() {
            const page = pageBuffer.subarray(0, pageSize);
            await store.write(pageId, page);
            lifetime.signal.throwIfAborted();
            if (pageId === 0) pageCache.set(pageId, page);
            pageId += 1;
            pageSize = 0;
            pageBlocks = 0;
            pageBuffer = null;
            cycleCount = indexedCycles;
            if (pageId === 1) openFirstPage();
            onProgress?.(cycleCount, byteProgress ? bytesRead : undefined);
        }

        let lastYield = performance.now();
        while (true) {
            lifetime.signal.throwIfAborted();
            if (!await input.ensure(2)) throw new Error('RVT 数据不完整');
            const count = bytes[input.offset] | (bytes[input.offset + 1] << 8);
            if (count === 0) {
                input.offset += 2;
                if (await input.ensure(1)) throw new Error('RVT 结束标记后存在多余数据');
                break;
            }
            if (count > blockSize) throw new Error('RVT 数据块长度无效');
            if (!await input.ensure(blockHeaderSize)) throw new Error('RVT 列标记不完整');
            if (version === 'RVT1' && bytes[input.offset + blockHeaderSize - 1] & 0xf0) {
                throw new Error('RVT 保留列标记无效');
            }
            let columns = 0;
            for (let field = 0; field < fieldCount; field += 1) {
                const mode = modeAt(bytes, input.offset, field);
                if (mode === 3) throw new Error('RVT 列编码无效');
                if (mode) columns += 1;
            }
            // Fill the largest possible block window once so column scans stay synchronous.
            await input.ensure(blockHeaderSize + columns * count * 10);
            const base = input.offset;
            const block = {start: indexedCycles + 1, count, offsets: new Uint32Array(fieldCount)};
            input.offset += blockHeaderSize;
            for (let field = 0; field < fieldCount; field += 1) {
                block.offsets[field] = input.offset - base;
                if (modeAt(bytes, base, field)) skipColumn(input, count);
            }
            const size = input.offset - base;
            if (pageSize && pageSize + size > pageLimit) await publishPage();
            if (!pageBuffer || pageSize + size > pageBuffer.length)
                pageBuffer = new Uint8Array(Math.max(pageSize + size, pageLimit));
            if (!blocks.length) {
                const pcs = decodeColumn(bytes, base, block, 0, indexState.scratch[0]);
                firstPc = wide(pcs[0], pcs[count]);
            }
            blockIndex(bytes, base, block, indexState);
            block.pageId = pageId;
            block.pageOffset = pageSize;
            blocks.push(block);
            indexedCycles += count;
            pageBuffer.set(bytes.subarray(base, input.offset), pageSize);
            pageSize += size;
            pageBlocks += 1;
            if (pageId === 0 || pageBlocks === 16) await publishPage();
            if (performance.now() - lastYield >= 32) {
                await rvtYieldToHost();
                lastYield = performance.now();
            }
        }
        if (pageSize) await publishPage();
        if (!cycleCount) throw new Error('轨迹没有周期记录');
    }

    // Fast rank lookup at any cycle. Blocks carry short, local counts so the
    // global index stays compact even when a long trace retires many instructions.
    function blockAt(cycle) {
        if (cycle < 1 || cycle > cycleCount || !Number.isInteger(cycle)) throw new RangeError('周期超出轨迹范围');
        const exact = blocks[Math.floor((cycle - 1) / blockSize)];
        if (exact && cycle >= exact.start && cycle < exact.start + exact.count) return exact;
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
        return block.retiredBefore + retiredInBlock(block, cycle - block.start);
    }

    function privilegeAt(cycle) {
        const block = blockAt(cycle);
        const modes = block.privileges;
        if (!modes) return block.firstPrivilege;
        const row = cycle - block.start;
        if (modes instanceof Uint8Array) return (modes[row >>> 2] >> ((row & 3) * 2)) & 3;
        const next = rvtLowerBound(modes, (row + 1) << 2);
        return next ? modes[next - 1] & 3 : block.firstPrivilege;
    }

    function forEachPrivilegeChange(visit) {
        let previous;
        for (const block of blocks) {
            if (block.start > cycleCount) break;
            if (previous !== undefined && previous !== block.firstPrivilege) {
                visit(block.start, block.firstPrivilege);
            }
            previous = block.firstPrivilege;
            const modes = block.privileges;
            if (modes instanceof Uint16Array) {
                for (const change of modes) {
                    previous = change & 3;
                    visit(block.start + (change >>> 2), previous);
                }
            } else if (modes) {
                for (let row = 1; row < block.count; row += 1) {
                    const mode = (modes[row >>> 2] >> ((row & 3) * 2)) & 3;
                    if (mode !== previous) visit(block.start + row, mode);
                    previous = mode;
                }
            }
        }
    }

    function retiredInBlock(block, row) {
        const word = row >>> 5;
        const mask = 0xffffffff >>> (31 - (row & 31));
        return block.retiredPrefix[word] + rvtBitCount(block.retiredWords[word] & mask);
    }

    function branchStatsAt(cycle) {
        if (branchPrediction === null) return null;
        if (cycle === 0) return {branches: 0, misses: 0};
        const block = blockAt(cycle);
        const row = cycle - block.start;
        return {
            branches: block.branchesBefore + (block.branchRows ? rvtRowRank(block.branchRows, row) : 0),
            misses: block.missesBefore + (block.wbMissRows ? rvtRowRank(block.wbMissRows, row) : 0)
        };
    }

    function keepRecent(cache, key, value, limit) {
        cache.delete(key);
        cache.set(key, value);
        if (cache.size > limit) cache.delete(cache.keys().next().value);
        return value;
    }

    function blockEntry(block) {
        if (!pageCache.has(block.pageId)) throw new Error('RVT 回放分段尚未解压');
        const entry = blockCache.get(block) ?? {
            block, columns: [], registers: block.registersBefore.slice(), registerThrough: -1
        };
        return keepRecent(blockCache, block, entry, blockCacheLimit);
    }

    function columnAt(entry, field) {
        if (entry.columns[field]) return entry.columns[field];
        const {block} = entry;
        const page = pageCache.get(block.pageId);
        if (modeAt(page, block.pageOffset, field) === 0)
            return entry.zeroColumn ??= new Uint32Array(block.count * 2);
        return entry.columns[field] = decodeColumn(page, block.pageOffset, block, field);
    }

    function branchStateAt(cycle) {
        if (!dynamicPrediction) return null;
        const block = blockAt(cycle);
        let current = block.branchCounterBefore;
        if (block.branchRows) {
            const entry = blockEntry(block);
            const row = cycle - block.start;
            const counters = entry.branchCounters ??= new Uint16Array(block.count);
            const through = entry.branchCounterThrough ?? -1;
            if (row > through) {
                const events = columnAt(entry, eventField);
                const pcs = columnAt(entry, wbState + 1);
                if (through >= 0) current = counters[through];
                for (let index = through + 1; index <= row; index += 1) {
                    if (events[index] & wbBranch) {
                        current = rvtPackBranchCounter(pcs[index], events[index] >>> wbCounterShift);
                    }
                    counters[index] = current;
                }
                entry.branchCounterThrough = row;
            }
            current = counters[row];
        }
        return {counter: current & 3, index: current ? (current >>> 2) - 1 : null};
    }

    function branchTableAt(cycle) {
        if (!dynamicPrediction) return null;
        const result = new Uint8Array(rvtBranchEntries);
        if (cycle === 0) return result;
        const block = blockAt(cycle);
        const row = cycle - block.start;
        let table = block.branchTableBefore;
        if (block.branchRows && rvtRowRank(block.branchRows, row)) {
            const entry = blockEntry(block);
            table = entry.branchTable ??= table.slice();
            let through = entry.branchTableThrough ?? -1;
            if (row < through) {
                table.set(block.branchTableBefore);
                through = -1;
            }
            if (row > through) {
                const events = columnAt(entry, eventField);
                const pcs = columnAt(entry, wbState + 1);
                for (let index = through + 1; index <= row; index += 1) {
                    if (events[index] & wbBranch) {
                        rvtSetBranchCounter(table, pcs[index], events[index] >>> wbCounterShift);
                    }
                }
                entry.branchTableThrough = row;
            }
        }
        for (let index = 0; index < result.length; index += 1) {
            result[index] = (table[index >>> 2] >>> ((index & 3) << 1)) & 3;
        }
        return result;
    }

    function isPrepared(cycle) {
        return pageCache.has(blockAt(cycle).pageId);
    }

    async function prepare(cycle, {signal: requestSignal} = {}) {
        const {pageId} = blockAt(cycle);
        requestSignal?.throwIfAborted();
        lifetime.signal.throwIfAborted();
        const resident = pageCache.get(pageId);
        if (resident) {
            keepRecent(pageCache, pageId, resident, pageCacheLimit);
            return;
        }

        // Serialize cache misses so rapid scrubbing cannot inflate many pages concurrently.
        const read = readQueue.then(async () => {
            requestSignal?.throwIfAborted();
            lifetime.signal.throwIfAborted();
            const page = pageCache.get(pageId) ?? await store.read(pageId);
            lifetime.signal.throwIfAborted();
            keepRecent(pageCache, pageId, page, pageCacheLimit);
            requestSignal?.throwIfAborted();
        });
        readQueue = read.catch(() => {});
        await read;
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

    function callStackAt(cycle) {
        const block = blockAt(cycle);
        const entry = blockEntry(block);
        const row = cycle - block.start;
        if (entry.stackThrough === undefined || row < entry.stackThrough) {
            entry.stackState = {
                node: block.stackBefore,
                hasLast: block.hasRetiredBefore,
                lastPcLow: block.lastPcLow,
                lastPcHigh: block.lastPcHigh,
                lastInsn: block.lastInsn,
                lastPriv: block.lastPriv,
                currentPriv: 0,
                topStale: block.topStaleBefore
            };
            entry.stackThrough = -1;
            entry.stackRowEvent = null;
        }
        const state = entry.stackState;
        const states = columnAt(entry, wbState);
        const events = columnAt(entry, eventField);
        const pcs = columnAt(entry, wbState + 1);
        const insns = columnAt(entry, wbState + 2);
        const flags = columnAt(entry, 2);
        const {count} = block;
        for (let index = entry.stackThrough + 1; index <= row; index += 1) {
            entry.stackRowEvent = applyStackRow(state, states[index], events[index],
                pcs[index], pcs[index + count], insns[index] >>> 0,
                flags[index] & 3, (flags[index] >> privilegeShift) & 3);
        }
        entry.stackThrough = row;

        const chain = [];
        for (let id = state.node; id; id = stackNodes[id].parent) chain.push(id);
        chain.reverse();
        const siteOf = id => stackSite(stackNodes[id].pcLow, stackNodes[id].pcHigh,
            stackNodes[id].insn);
        let fetched = null;
        const ifState = columnAt(entry, stageStart)[row];
        if (ifState === 1) {
            const ifPcs = columnAt(entry, stageStart + 1);
            const ifInsns = columnAt(entry, stageStart + 2);
            fetched = stackSite(ifPcs[row], ifPcs[row + count], ifInsns[row] >>> 0);
        }
        const current = state.topStale && fetched ? fetched
            : state.hasLast ? stackSite(state.lastPcLow, state.lastPcHigh, state.lastInsn)
            : fetched;
        const frames = [];
        if (!chain.length) {
            frames.push({site: current, entry: null, depth: 0, priv: state.currentPriv});
        } else {
            frames.push({site: siteOf(chain[0]), entry: null, depth: 0,
                priv: stackNodes[chain[0]].priv});
            for (let index = 0; index < chain.length; index += 1) {
                const id = chain[index];
                const node = stackNodes[id];
                const top = index === chain.length - 1;
                frames.push({
                    site: top ? current : siteOf(chain[index + 1]),
                    entry: {kind: node.kind, site: siteOf(id)},
                    depth: index + 1,
                    priv: top ? state.currentPriv : stackNodes[chain[index + 1]].priv
                });
            }
        }
        return {frames, event: entry.stackRowEvent};
    }

    function readStage(value, index, space) {
        const start = stageStart + index * stageWidth;
        const state = Number(value(start));
        if (state === 0) return null;
        if (state >= states.length) throw new Error('RVT 流水段状态无效');
        const insn = value(start + 2);
        const opcode = insn & 0x7fn;
        const address = value(start + 1);
        const cause = value(start + 3);
        const pc = rvtPcKey(address);
        const confirmed = (index !== 0 || !cause) &&
            rvtHasInstruction(instructionGroups.get(space)?.words, pc, Number(insn));
        const group = confirmed ? space : rvtUnknownGroup;
        if (!confirmed && (index !== 0 || !cause)) {
            collectInstruction(getInstructionGroup(group), pc, Number(insn));
        }
        const stage = {pc: word(address), insn: hex(insn, 8), state: states[state], group};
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

    function flowKind(stage) {
        switch (Number(stage?.insn) & 0x7f) {
        case 0x63: return 'branch';
        case 0x6f: return 'jal';
        case 0x67: return 'jalr';
        default: throw new Error('RVT 分支指令无效');
        }
    }

    function readBranch(value, nextPc, flags, event, stages) {
        let fetch = null;
        let resolve = null;
        let retire = null;
        if (flags & ifFlow) {
            const kind = flowKind(stages.IF);
            fetch = {
                kind, pc: stages.IF.pc, predicted: nextPc,
                counter: dynamicPrediction && kind === 'branch' ? (flags >>> ifCounterShift) & 3 : null
            };
        }
        if (flags & exResolved) {
            const kind = flowKind(stages.EX);
            const predicted = word(value(exPredictedField));
            const actual = word(value(exActualField));
            resolve = {
                kind, pc: stages.EX.pc, predicted, actual, taken: Boolean(flags & exTaken),
                miss: predicted !== actual,
                counter: dynamicPrediction && kind === 'branch' ? (flags >>> exCounterShift) & 3 : null
            };
        }
        if (event & wbBranch) {
            if (flowKind(stages.WB) !== 'branch') throw new Error('RVT 分支退休指令无效');
            retire = {
                pc: stages.WB.pc, miss: Boolean(event & wbMiss), taken: Boolean(event & wbTaken),
                from: dynamicPrediction ? (event >> 21) & 3 : null,
                to: dynamicPrediction ? (event >>> wbCounterShift) & 3 : null
            };
        }
        return {fetch, resolve, retire};
    }

    function frameAt(cycle) {
        const cached = frameCache.get(cycle);
        if (cached) return keepRecent(frameCache, cycle, cached, frameCacheLimit);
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
        const satp = columnAt(entry, satpField);
        const priv = (flags >> privilegeShift) & 3;
        const startPriv = flags & 3;
        const space = rvtAddressSpace(priv, satp[row], satp[row + block.count]);
        // A write to satp or a privilege change flushes the pipeline before IF runs.
        // The latches reported on that cycle still belong to the context at its start.
        const previousSpace = rvtAddressSpace(startPriv,
            row ? satp[row - 1] : block.satpBeforeLow,
            row ? satp[row - 1 + block.count] : block.satpBeforeHigh);
        const contextChanged = previousSpace !== space || startPriv !== priv;
        const contextUnclear = contextChanged && (((flags >> 9) & 7) !== 4 || columnAt(entry, stageStart)[row]);
        const stageSpace = contextUnclear ? rvtUnknownGroup : previousSpace;
        const stages = {};
        for (const [index, name] of names.entries()) stages[name] = readStage(value, index, stageSpace);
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
            cycle, xlen, pc, next_pc: word(value(1)), retired: block.retiredBefore + retiredInBlock(block, row),
            priv, fetchPriv: contextUnclear ? null : startPriv, redirect,
            halted: Boolean(flags & 16), irq_draining: Boolean(flags & 32),
            stages, control, write, trap, group: space
        };
        if ((flags & (ifFlow | exResolved)) || (event & wbBranch)) {
            frame.branch = readBranch(value, frame.next_pc, flags, event, stages);
        }
        return keepRecent(frameCache, cycle, frame, frameCacheLimit);
    }

    // Only used for source matching. Reuse the page store and skip blocks
    // without user execution without reading their compressed pages.
    async function scanUserRuns(observe, finish, {signal: requestSignal} = {}) {
        await done;
        const scratch = Array.from({length: 6}, () => new Uint32Array(blockSize * 2));
        let pageId;
        let page;
        let group;
        let start;
        let lastYield = performance.now();

        function change(next, cycle) {
            if (next === group) return;
            if (group !== undefined) finish(group, start, cycle);
            group = next;
            start = cycle;
        }

        for (const block of blocks) {
            requestSignal?.throwIfAborted();
            lifetime.signal.throwIfAborted();
            if (!block.hasUser) {
                change(undefined, block.start);
                continue;
            }
            if (pageId !== block.pageId) {
                pageId = block.pageId;
                page = pageCache.get(pageId) ?? await store.read(pageId);
                requestSignal?.throwIfAborted();
                lifetime.signal.throwIfAborted();
            }
            const {count, pageOffset: base} = block;
            const column = (field, slot) => decodeColumn(page, base, block, field, scratch[slot]);
            const flags = column(2, 0);
            const satp = xlen === 64 && modeAt(page, base, satpField) ? column(satpField, 1) : null;
            const state = column(stageStart, 2);
            const pcs = column(stageStart + 1, 3);
            const insns = column(stageStart + 2, 4);
            const causes = modeAt(page, base, stageStart + 3) ? column(stageStart + 3, 5) : null;
            let low = block.satpBeforeLow;
            let high = block.satpBeforeHigh;
            for (let row = 0; row < count; row += 1) {
                if ((flags[row] & 3) === 0) {
                    const space = rvtAddressSpace(0, low, high);
                    change(space === rvtUnknownGroup ? undefined : space, block.start + row);
                    if (group !== undefined && state[row] === 1 && !causes?.[row] &&
                        ((flags[row] >> privilegeShift) & 3) === 0 &&
                        (!satp || (satp[row] === low && satp[row + count] === high))) {
                        observe(wide(pcs[row], pcs[row + count]), insns[row]);
                    }
                } else if (group !== undefined) {
                    change(undefined, block.start + row);
                }
                low = satp ? satp[row] : 0;
                high = satp ? satp[row + count] : 0;
            }
            if (performance.now() - lastYield >= 24) {
                await rvtYieldToHost();
                lastYield = performance.now();
            }
        }
        change(undefined, cycleCount + 1);
    }

    const done = index().catch(async error => {
        failBeforeOpen(error);
        await reader.cancel().catch(() => {});
        throw error;
    }).finally(() => reader.releaseLock());
    // The first page can be consumed before the application attaches its completion handler.
    done.catch(() => {});
    try {
        await firstPage;
    } catch (error) {
        await close();
        throw error;
    }
    return {
        get cycleCount() { return cycleCount; },
        get instructionCount() { return instructionCount; },
        uartEvents, xlen, firstPc, branchPrediction, retiredAt, privilegeAt, forEachPrivilegeChange,
        branchStatsAt, branchStateAt, branchTableAt, callStackAt,
        isPrepared, prepare, frameAt, registersAt, instructionGroups, scanUserRuns, done, close
    };
}
