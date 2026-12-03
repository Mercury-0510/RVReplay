'use strict';

const {h, render, Fragment} = preact;
const byId = (id) => document.getElementById(id);
const traceInput = byId('trace-file');
const imageInput = byId('image-file');
const importStatus = byId('import-status');
const pipeline = byId('pipeline');
const registers = byId('registers');
const cycleControl = byId('cycle');
const speedControl = byId('speed');
const numberControl = byId('number-format');
const play = byId('play');
const previous = byId('previous');
const next = byId('next');
const position = byId('position');
const pcFeedback = byId('pc-feedback');
const wbFeedback = byId('wb-feedback');
const machine = byId('machine');
const facts = byId('facts');
const pipelineNotice = byId('pipeline-notice');
const stageDetails = byId('stage-details');
const detailScroll = byId('detail-scroll');
const controlFacts = byId('control-facts');
const csrDetails = byId('csr-details');
const csrRows = byId('csr-rows');
const programScroll = byId('program-scroll');
const programRows = byId('program-rows');
const follow = byId('follow');
const cpiChart = createCpiChart(byId('cpi-chart'), seek);
const rowHeight = parseFloat(getComputedStyle(programScroll).getPropertyValue('--row-height'));
const stageNames = ['IF', 'ID', 'EX', 'MEM', 'WB'];
const stateLabels = {
    advance: '前进', idle: '空闲', waiting: '停顿', held: '保留',
    flushed: '冲刷', retired: '退休', trap: '陷阱'
};
const privilege = {0: 'U', 1: 'S', 3: 'M'};
const irqNames = {1: 'SSIP', 5: 'STIP', 7: 'MTIP', 9: 'SEIP', 11: 'MEIP'};
const irqDescriptions = {1: 'S 模式软件', 5: 'S 模式定时器', 7: 'M 模式定时器', 9: 'S 模式外部', 11: 'M 模式外部'};
const trapNames = {
    0: '取指地址未对齐', 1: '取指访问异常', 2: '非法指令', 3: '断点',
    4: '加载地址未对齐', 5: '加载访问异常', 6: '存储地址未对齐', 7: '存储访问异常',
    8: 'U 模式 ECALL', 9: 'S 模式 ECALL', 11: 'M 模式 ECALL',
    12: '取指缺页', 13: '加载缺页', 15: '存储缺页'
};
const csrFields = {
    mstatus: '机器状态', sstatus: 'S 模式状态', mie: '中断使能', mip: '待处理中断',
    sie: 'S 模式中断使能', sip: 'S 模式待处理中断', mideleg: '中断委托', medeleg: '异常委托',
    satp: '页表配置', mtvec: 'M 模式陷阱入口', mepc: 'M 模式异常或返回 PC',
    mcause: 'M 模式陷阱原因', mtval: 'M 模式陷阱附加值', mscratch: 'M 模式暂存',
    stvec: 'S 模式陷阱入口', sepc: 'S 模式异常或返回 PC',
    scause: 'S 模式陷阱原因', stval: 'S 模式陷阱附加值', sscratch: 'S 模式暂存',
    mcounteren: 'M 模式计数器访问许可', scounteren: 'S 模式计数器访问许可'
};
const factsToDisplay = [
    ['PC', 'pc'], ['机器码', 'insn'], ['rs1 锁存值', 'rs1_value', true],
    ['rs2 锁存值', 'rs2_value', true], ['立即数', 'imm', true], ['CSR 地址', 'csr_addr'],
    ['执行结果', 'result', true],
    ['EX 剩余拍数', 'ex_cycles_left'], ['虚拟地址', 'va'], ['物理地址', 'pa'],
    ['异常原因码', 'cause'], ['tval', 'tval', true]
];
const marks = new Map();
let trace;
let snapshot;
let lines = [];
let instructionLines = new Map();
let xlen = 0;
let importController;
let traceName = '';
let cycle = 1;
let selected = null;
let timer = null;

function formatValue(hex) {
    const value = BigInt(hex);
    if (numberControl.value === 'signed') return BigInt.asIntN(xlen, value).toString();
    const word = BigInt.asUintN(xlen, value);
    if (numberControl.value === 'unsigned') return word.toString();
    return '0x' + word.toString(16).padStart(xlen / 4, '0');
}

function showProgram(imageWords = [], imageName) {
    const words = new Map();
    for (const source of [imageWords, trace.instructions]) {
        for (const [pc, word] of source) {
            const address = wordHex(pc);
            const insn = '0x' + word.toString(16).padStart(8, '0');
            const key = address + '/' + insn;
            if (!words.has(key)) words.set(key, {pc, word, address});
        }
    }
    lines = Array.from(words.values()).sort((a, b) =>
        a.pc === b.pc ? a.word - b.word : a.pc < b.pc ? -1 : 1);
    for (const [index, instruction] of lines.entries()) instruction.index = index;
    instructionLines = words;
    byId('program-source').textContent = imageName ?? '轨迹中的指令';
    byId('program-space').style.height = lines.length * rowHeight + 'px';
    programScroll.scrollTop = 0;
}

function instructionFor(stage) {
    return stage ? instructionLines.get(stage.pc + '/' + stage.insn) : undefined;
}

function instructionText(instruction) {
    return instruction.text ??= disassembleRiscv(instruction.word, instruction.pc, xlen);
}

function assembly(info) {
    const instruction = instructionFor(info);
    return instruction ? instructionText(instruction) : '—';
}

function Pipeline({frame, control, selected, onSelect}) {
    return stageNames.map(name => {
        const info = frame.stages[name];
        const state = stageState(frame, name, control);
        const label = name === 'ID' && state === 'waiting' ? '等待写回' : stateLabels[state];
        const instruction = assembly(info);
        const pc = info ? '0x' + BigInt(info.pc).toString(16) : '';
        return h('button', {
            key: name, class: 'stage', type: 'button', 'data-stage': name, 'data-state': state,
            'aria-pressed': name === selected, onClick: () => onSelect(name)
        },
            h('span', {class: 'module'}, h('strong', null, name), h('span', {class: 'state'}, label)),
            h('code', {class: 'assembly', title: info ? instruction : ''}, instruction),
            h('code', {class: 'stage-pc', title: info?.pc ?? ''}, pc)
        );
    });
}

function Registers({values, written}) {
    return Array.from(values, (value, rd) =>
        h('div', {key: rd, class: 'register', 'data-written': rd === written},
            h('span', {class: 'register-name'}, 'x' + rd),
            h('code', null, formatValue(value))
        )
    );
}

function ProgramRow({index, address, instruction, occupied, selected, count}) {
    const active = occupied.length > 0;
    const current = occupied.some(entry => entry.name === selected);
    return h('div', {
        class: 'program-row' + (active ? ' active' : '') + (current ? ' selected' : ''),
        'data-line': index, role: 'listitem', 'aria-posinset': index + 1, 'aria-setsize': count
    },
        h('span', {class: 'program-marks'}, occupied.map(({name, state}) =>
            h('span', {
                key: name, class: 'stage-mark', 'data-state': state, title: name + ' · ' + stateLabels[state]
            }, name)
        )),
        h('code', null, address),
        h('code', null, instruction)
    );
}

function renderProgram() {
    if (!lines.length) {
        programRows.style.top = '0';
        render(h('div', {class: 'program-empty'}, '轨迹没有指令记录'), programRows);
        return;
    }
    const first = Math.max(0, Math.floor(programScroll.scrollTop / rowHeight) - 4);
    const end = Math.min(lines.length, first + Math.ceil(programScroll.clientHeight / rowHeight) + 8);
    const visible = [];
    for (let index = first; index < end; index += 1) {
        const instruction = lines[index];
        visible.push(h(ProgramRow, {
            key: index, index, address: instruction.address, instruction: instructionText(instruction),
            occupied: marks.get(index) ?? [], selected, count: lines.length
        }));
    }
    programRows.style.top = first * rowHeight + 'px';
    render(visible, programRows);
}

function updateProgram(frame, locate) {
    marks.clear();
    for (const name of stageNames) {
        const info = frame.stages[name];
        const instruction = instructionFor(info);
        if (!instruction) continue;
        const sameRow = marks.get(instruction.index) ?? [];
        sameRow.push({name, state: info.state});
        marks.set(instruction.index, sameRow);
    }
    const target = instructionFor(frame.stages[selected ?? 'IF'])?.index;
    if (locate && target !== undefined) {
        const top = programScroll.scrollTop;
        const visibleHeight = programScroll.clientHeight - rowHeight;
        const targetTop = target * rowHeight;
        if (targetTop < top || targetTop + rowHeight > top + visibleHeight) {
            programScroll.scrollTop = Math.max(0, targetTop - visibleHeight / 3);
        }
    }
    renderProgram();
}

function stageState(frame, name, control) {
    return frame.stages[name]?.state ??
        (name === 'IF' && control.flush ? 'flushed' : name === 'IF' && control.stall ? 'held' : 'idle');
}

function causeLabel(kind, code) {
    if (code === null) return kind === 'interrupt' ? '中断' : '异常';
    if (kind === 'interrupt') {
        return irqDescriptions[code] ? irqDescriptions[code] + '中断（' + irqNames[code] + ' / ' + code + '）' : '中断 ' + code;
    }
    return trapNames[code] ? trapNames[code] + '（' + code + '）' : '异常 ' + code;
}

function showPipelineNotice(frame, control) {
    let text = '';
    let state = 'flushed';
    if (frame.trap) {
        text = causeLabel(frame.trap.type, frame.trap.code) + ' · 清空年轻级';
        if (frame.redirect) text += ' · PC → ' + frame.next_pc;
        if (frame.halted) text += ' · 已停机';
        state = 'trap';
    } else if (frame.redirect) {
        text = (frame.redirect === 'EX' ? '分支或跳转' : '提交侧重定向') +
            ' · 冲刷年轻级 · PC → ' + frame.next_pc;
    } else if (frame.halted) {
        text = '到达停止位置 · 清空年轻级';
    } else if (control.flush) {
        text = control.flush + ' 检出异常 · 冲刷年轻级';
    } else if (control.stall) {
        const reasons = {
            ID: 'ID 等待操作数写回 · 暂停取指',
            EX: 'EX 多周期执行 · 前级保留',
            MEM: 'MEM 多周期访存 · 前级保留',
            IRQ: '等待流水线排空以响应中断 · 暂停取指'
        };
        text = reasons[control.stall] ?? '';
        state = 'waiting';
    }
    pipelineNotice.hidden = !text;
    pipelineNotice.dataset.state = state;
    pipelineNotice.textContent = text;
}

function Facts({fields}) {
    return fields.map(([label, value, note]) =>
        h(Fragment, {key: label},
            h('dt', null, label),
            h('dd', null, h('code', null, value), note && h('span', {class: 'csr-info'}, note))
        )
    );
}

function showDetails(frame, control) {
    stageDetails.toggleAttribute('data-open', selected !== null);
    if (selected === null) return;

    const info = frame.stages[selected];
    const state = stateLabels[stageState(frame, selected, control)];
    byId('detail-title').textContent = selected + ' · ' + (info ? assembly(info) : state);
    const fields = [['阶段状态', state]];
    if (selected === 'IF') fields.push(['待取指 PC', frame.pc], ['下一拍 PC', frame.next_pc]);
    if (info) {
        for (const [label, key, numeric] of factsToDisplay) {
            if (info[key] !== undefined) fields.push([label, numeric ? formatValue(info[key]) : info[key]]);
        }
        if (info.rd !== undefined) fields.push(['目标寄存器', 'x' + info.rd]);
        if (selected === 'WB' && frame.write) {
            fields.push(['本拍写回', 'x' + frame.write.rd + ' ← ' + formatValue(frame.write.value)]);
        }
    }
    render(h(Facts, {fields}), facts);
}

function bitsSet(word, names) {
    return Object.entries(names).filter(([bit]) => word & (1n << BigInt(bit)))
        .map(([, name]) => name).join(' · ') || '无';
}

function wordHex(word) {
    return '0x' + word.toString(16).padStart(xlen / 4, '0');
}

function statusBits(word, supervisorOnly) {
    const fields = [[1, 'SIE'], [5, 'SPIE'], [18, 'SUM'], [19, 'MXR']];
    if (!supervisorOnly) fields.unshift([3, 'MIE'], [7, 'MPIE'], [17, 'MPRV'], [20, 'TVM']);
    const values = fields.map(([bit, name]) => name + '=' + ((word >> BigInt(bit)) & 1n));
    values.push('SPP=' + (word & 0x100n ? 'S' : 'U'));
    if (!supervisorOnly) values.push('MPP=' + (privilege[(word >> 11n) & 3n] ?? '保留'));
    return values.join(' · ');
}

function csrExplanation(name, word) {
    switch (name) {
    case 'mstatus': case 'sstatus': return statusBits(word, name === 'sstatus');
    case 'mie': case 'mip': case 'sie': case 'sip': case 'mideleg': return bitsSet(word, irqNames);
    case 'medeleg': return bitsSet(word, trapNames);
    case 'satp': {
        const mode = word >> (xlen === 64 ? 60n : 31n);
        if (mode === 0n) return 'Bare';
        if (xlen === 64 && mode === 8n) {
            const root = (word & ((1n << 44n) - 1n)) << 12n;
            return 'Sv39 · 根页表 PA ' + wordHex(root);
        }
        return 'MODE=' + mode;
    }
    case 'mtvec': case 'stvec':
        if (word === 0n) return '未设置';
        return ((word & 3n) === 1n ? 'Vectored' : 'Direct') + ' · 入口 ' + wordHex(word & ~3n);
    case 'mcause': case 'scause': {
        const flag = 1n << BigInt(xlen - 1);
        return word === 0n ? csrFields[name] : causeLabel(word & flag ? 'interrupt' : 'trap', word & (flag - 1n));
    }
    case 'mcounteren': case 'scounteren': return bitsSet(word, {0: 'cycle', 1: 'time', 2: 'instret'});
    default: return csrFields[name];
    }
}

function CsrRows({csr, previous}) {
    return Object.keys(csrFields).map(name => {
        const word = BigInt(csr[name] ?? '0x0');
        const changed = Boolean(previous && BigInt(previous[name] ?? '0x0') !== word);
        return h('tr', {
            key: name, 'data-csr': name, 'data-changed': changed, title: changed ? '与前一拍不同' : ''
        },
            h('th', {scope: 'row', class: 'mono'}, name),
            h('td', {class: 'mono'}, wordHex(word)),
            h('td', {class: 'muted'}, csrExplanation(name, word))
        );
    });
}

function showControl(frame) {
    const control = frame.control;
    const csr = control.csr;
    const word = name => BigInt(csr[name] ?? '0x0');
    const fields = [
        ['mstatus', wordHex(word('mstatus')), csrExplanation('mstatus', word('mstatus'))],
        ['satp', wordHex(word('satp')), csrExplanation('satp', word('satp'))],
        ['待处理中断', bitsSet(word('mip'), irqNames), '使能：' + bitsSet(word('mie'), irqNames)],
        ['硬件中断线', bitsSet(BigInt(control.irq_lines), irqNames)],
        ['设备 time', BigInt(control.time).toString()],
        ['LR/SC 保留', control.reservation ? control.reservation.pa + ' · ' + control.reservation.width + ' 字节' : '无']
    ];
    if (control.tlb_generation !== undefined) fields.push(['TLB 世代', BigInt(control.tlb_generation).toString()]);
    if (frame.trap) fields.push([frame.trap.type === 'interrupt' ? '中断恢复 PC' : '异常指令 PC', frame.trap.pc]);
    render(h(Facts, {fields}), controlFacts);
    showCsrDetails();
}

function showCsrDetails() {
    if (!csrDetails.open || !snapshot) return;
    const {frame} = snapshot;
    const previous = frame.cycle > 1 ? trace.frameAt(frame.cycle - 1).control.csr : undefined;
    render(h(CsrRows, {csr: frame.control.csr, previous}), csrRows);
}

function readSnapshot(source, target) {
    return {
        frame: source.frameAt(target),
        values: source.registersAt(target)
    };
}

function showCycle(locate = follow.checked) {
    if (snapshot.frame.cycle !== cycle) snapshot = readSnapshot(trace, cycle);
    const {frame, values} = snapshot;
    const control = frame.control;
    cycleControl.value = cycle;
    position.textContent = cycle + ' / ' + trace.cycleCount;
    cpiChart.showCycle(cycle);
    previous.disabled = cycle === 1;
    next.disabled = cycle === trace.cycleCount;
    const summary = [
        'PC ' + frame.pc,
        privilege[frame.priv] ?? frame.priv,
        '已退休 ' + frame.retired
    ];
    if (frame.irq_draining) summary.push('等待中断');
    if (frame.halted) summary.push('已停机');
    machine.textContent = summary.join(' · ');
    machine.title = machine.textContent;
    pcFeedback.dataset.active = Boolean(frame.redirect);
    pcFeedback.dataset.source = frame.redirect ?? '';
    pcFeedback.firstElementChild.textContent = frame.redirect
        ? (frame.redirect === 'EX' ? 'EX' : '提交侧') + ' → PC ' + frame.next_pc
        : '重定向至 PC';
    wbFeedback.dataset.active = Boolean(frame.write);
    wbFeedback.firstElementChild.textContent = frame.write
        ? 'WB → x' + frame.write.rd + ' · ' + formatValue(frame.write.value)
        : 'WB → 寄存器堆';

    render(h(Pipeline, {frame, control, selected, onSelect: selectStage}), pipeline);
    render(h(Registers, {values, written: frame.write?.rd}), registers);
    showPipelineNotice(frame, control);
    showDetails(frame, control);
    showControl(frame);
    updateProgram(frame, locate);
}

function pause() {
    window.clearInterval(timer);
    timer = null;
    play.textContent = '播放';
}

function seek(target) {
    pause();
    cycle = Math.max(1, Math.min(target, trace.cycleCount));
    showCycle();
}

function start() {
    if (trace.cycleCount <= 1) return;
    if (cycle === trace.cycleCount) cycle = 1;
    play.textContent = '暂停';
    showCycle();
    timer = window.setInterval(() => {
        cycle += 1;
        showCycle();
        if (cycle === trace.cycleCount) pause();
    }, 1000 / Number(speedControl.value));
}

function selectStage(name) {
    if (selected !== name) detailScroll.scrollTop = 0;
    selected = name;
    showCycle(name !== null || follow.checked);
}

document.addEventListener('click', event => {
    const {target} = event;
    if (selected !== null && target instanceof Element &&
        !target.closest('.stage-details, #cpi-plot, button, label, input, select, summary, a')) {
        selectStage(null);
    }
});

programScroll.addEventListener('scroll', renderProgram);
window.addEventListener('resize', renderProgram);
follow.addEventListener('change', () => updateProgram(snapshot.frame, follow.checked));
csrDetails.addEventListener('toggle', showCsrDetails);
numberControl.addEventListener('change', () => showCycle(false));
cycleControl.addEventListener('input', () => seek(Number(cycleControl.value)));
document.addEventListener('keydown', event => {
    const {key, target} = event;
    if (key !== 'ArrowLeft' && key !== 'ArrowRight') return;
    if (!trace || event.defaultPrevented || event.isComposing ||
        event.altKey || event.ctrlKey || event.metaKey || event.shiftKey) return;
    if (target instanceof HTMLElement &&
        (target.isContentEditable || target.matches('select, textarea, input:not([type="file"], #cycle)'))) return;

    event.preventDefault();
    seek(cycle + (key === 'ArrowLeft' ? -1 : 1));
});
previous.addEventListener('click', () => seek(cycle - 1));
next.addEventListener('click', () => seek(cycle + 1));
play.addEventListener('click', () => timer === null ? start() : pause());
speedControl.addEventListener('change', () => {
    if (timer !== null) {
        pause();
        start();
    }
});

function loadTrace(loaded) {
    snapshot = readSnapshot(loaded, 1);
    trace = loaded;
    xlen = trace.xlen;
    cycle = 1;
    selected = null;
    detailScroll.scrollTop = 0;
    position.style.width = (2 * String(trace.cycleCount).length + 3) + 'ch';
    cycleControl.max = trace.cycleCount;
    cycleControl.disabled = trace.cycleCount <= 1;
    play.disabled = cycleControl.disabled;
    byId('arch').textContent = 'riscv-sim / RV' + xlen + 'IMA';
    byId('replay').hidden = false;
    cpiChart.load(loaded);
    showProgram();
    showCycle();
}

async function importFile(input) {
    const file = input.files[0];
    if (!file) return;
    importController?.abort();
    const controller = new AbortController();
    importController = controller;
    const isTrace = input === traceInput;
    pause();
    if (isTrace) imageInput.disabled = true;
    importStatus.dataset.error = 'false';
    importStatus.textContent = '正在读取 ' + file.name;
    try {
        const content = await (isTrace ? readRvtTrace(file, {
            signal: controller.signal,
            onProgress(completed) {
                if (!controller.signal.aborted) {
                    importStatus.textContent = file.name + ' · 已索引 ' + completed.toLocaleString('zh-CN') + ' 拍';
                }
            }
        }) : file.arrayBuffer());
        if (controller.signal.aborted) return;
        if (isTrace) {
            loadTrace(content);
            traceName = file.name;
            imageInput.value = '';
        } else {
            showProgram(readRiscvProgram(content, xlen, trace.firstPc), file.name);
            showCycle(true);
        }
        importStatus.textContent = traceName + ' · ' + trace.cycleCount.toLocaleString('zh-CN') + ' 拍';
    } catch (error) {
        if (controller.signal.aborted) return;
        importStatus.dataset.error = 'true';
        importStatus.textContent = file.name + ' · ' + error.message;
        input.value = '';
    } finally {
        if (importController === controller) {
            imageInput.disabled = !trace;
            importController = null;
        }
    }
}

traceInput.addEventListener('change', () => importFile(traceInput));
imageInput.addEventListener('change', () => importFile(imageInput));
