'use strict';

const {h, render, Fragment} = preact;
const byId = (id) => document.getElementById(id);
const exampleButton = document.querySelector('#open-example[data-example-root]');
const traceInput = byId('trace-file');
const imageInput = byId('image-file');
const imageButton = byId('open-image');
const sourceInput = byId('source-file');
const sourceButton = byId('open-source');
const userSourceInput = byId('user-source-files');
const userSourceButton = byId('open-user-source');
const importStatus = byId('import-status');
const loadProgress = byId('load-progress');
const loadProgressBar = byId('load-progress-bar');
const pipeline = byId('pipeline');
const registers = byId('registers');
const cycleControl = byId('cycle');
const cycleJump = byId('cycle-jump');
const cycleTarget = byId('cycle-target');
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
const detailTitle = byId('detail-title');
const detailScroll = byId('detail-scroll');
const controlFacts = byId('control-facts');
const callstack = byId('callstack');
const callstackEmpty = byId('callstack-empty');
const callstackSummary = byId('callstack-summary');
const csrPanel = byId('csr-panel');
const csrChanges = byId('csr-changes');
const csrDetails = byId('csr-details');
const csrRows = byId('csr-rows');
const csrScroll = csrRows.closest('.csr-scroll');
const programScroll = byId('program-scroll');
const programRows = byId('program-rows');
const programSource = byId('program-source');
const programGroup = byId('program-group');
const programImageOption = programGroup.querySelector('[value="image"]');
const follow = byId('follow');
const listingSwitch = byId('listing-switch');
const assemblyTools = byId('assembly-tools');
const sourcePanel = byId('source-panel');
const sourceReplay = createSourceReplay(sourcePanel);
const workspace = byId('workspace');
const workspaceTabs = byId('workspace-tabs');
const viewTabs = Array.from(workspaceTabs.querySelectorAll('[role="tab"]'));
const branchTab = viewTabs.find(tab => tab.dataset.view === 'predictor');
const shortViewport = matchMedia('(max-height: 520px)');
const tabsViewport = matchMedia('(max-width: 1040px), (max-height: 620px)');
const branchPanel = byId('branch-prediction');
const branchTableDialog = byId('branch-table-dialog');
const branchTableBody = byId('branch-table');
const branchTableCurrent = byId('branch-table-current');
const cpiPanel = byId('cpi-chart');
const privilege = {0: 'U', 1: 'S', 3: 'M'};
const cpiChart = createCpiChart(cpiPanel, seek, privilege);
const rowHeight = parseFloat(getComputedStyle(programScroll).getPropertyValue('--row-height'));
const stageNames = ['IF', 'ID', 'EX', 'MEM', 'WB'];
const stateLabels = {
    advance: '前进', idle: '空闲', waiting: '停顿', held: '保留',
    flushed: '冲刷', retired: '退休', trap: '陷阱'
};
const branchPolicies = {
    none: {label: '顺序取指', rule: 'IF 沿 PC + 4 取指，EX 确定跳转目标。'},
    static: {label: '静态预测', rule: '后向条件分支预测跳转，前向条件分支预测顺序取指。'},
    '1bit': {label: '1 位预测', states: ['不跳', '跳转']},
    '2bit': {label: '2 位饱和计数', states: ['强不跳', '弱不跳', '弱跳转', '强跳转']}
};
const branchStageLabels = {fetch: '预测', hit: '命中', miss: '误预测', jump: '跳转'};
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
const termNames = {
    IF: 'Instruction Fetch · 取指', ID: 'Instruction Decode · 译码',
    EX: 'Execute · 执行', MEM: 'Memory Access · 访存', WB: 'Write Back · 写回',
    M: 'Machine Mode · 机器模式', S: 'Supervisor Mode · 监管模式', U: 'User Mode · 用户模式',
    PC: 'Program Counter · 程序计数器', PA: 'Physical Address · 物理地址',
    TLB: 'Translation Lookaside Buffer · 地址转换缓存',
    'LR/SC': 'Load-Reserved / Store-Conditional · 加载保留／条件存储',
    time: 'Time Counter · 时间计数器', cycle: 'Cycle Counter · 周期计数器',
    instret: 'Instructions Retired Counter · 指令退休计数器',
    Bare: 'Bare Addressing · 关闭地址转换', Sv39: '39-bit Supervisor Virtual Addressing · 39 位虚拟地址分页',
    MODE: 'Address Translation Mode · 地址转换模式',
    'U 模式 ECALL': 'Environment Call from User Mode · 用户模式环境调用',
    'S 模式 ECALL': 'Environment Call from Supervisor Mode · 监管模式环境调用',
    'M 模式 ECALL': 'Environment Call from Machine Mode · 机器模式环境调用',
    MIE: 'Machine Interrupt Enable', MPIE: 'Machine Previous Interrupt Enable',
    SIE: 'Supervisor Interrupt Enable', SPIE: 'Supervisor Previous Interrupt Enable',
    MPP: 'Machine Previous Privilege', SPP: 'Supervisor Previous Privilege',
    MPRV: 'Modify Privilege', TVM: 'Trap Virtual Memory',
    SUM: 'Supervisor User Memory Access', MXR: 'Make Executable Readable',
    SSIP: 'Supervisor Software Interrupt Pending', SSIE: 'Supervisor Software Interrupt Enable',
    STIP: 'Supervisor Timer Interrupt Pending', STIE: 'Supervisor Timer Interrupt Enable',
    MTIP: 'Machine Timer Interrupt Pending', MTIE: 'Machine Timer Interrupt Enable',
    SEIP: 'Supervisor External Interrupt Pending', SEIE: 'Supervisor External Interrupt Enable',
    MEIP: 'Machine External Interrupt Pending', MEIE: 'Machine External Interrupt Enable',
    SSI: 'Supervisor Software Interrupt', STI: 'Supervisor Timer Interrupt',
    SEI: 'Supervisor External Interrupt',
    mstatus: 'Machine Status Register', sstatus: 'Supervisor Status Register',
    mie: 'Machine Interrupt Enable Register', mip: 'Machine Interrupt Pending Register',
    sie: 'Supervisor Interrupt Enable Register', sip: 'Supervisor Interrupt Pending Register',
    mideleg: 'Machine Interrupt Delegation Register', medeleg: 'Machine Exception Delegation Register',
    satp: 'Supervisor Address Translation and Protection Register',
    mtvec: 'Machine Trap Vector Base Address Register', stvec: 'Supervisor Trap Vector Base Address Register',
    mepc: 'Machine Exception Program Counter', sepc: 'Supervisor Exception Program Counter',
    mcause: 'Machine Trap Cause Register', scause: 'Supervisor Trap Cause Register',
    mtval: 'Machine Trap Value Register', stval: 'Supervisor Trap Value Register',
    mscratch: 'Machine Scratch Register', sscratch: 'Supervisor Scratch Register',
    mcounteren: 'Machine Counter Enable Register', scounteren: 'Supervisor Counter Enable Register'
};
const irqBits = Object.entries(irqNames);
const supervisorIrqBits = irqBits.filter(([, name]) => name.startsWith('S'));
const irqEnableBits = irqBits.map(([bit, name]) => [bit, name.slice(0, -1) + 'E']);
const supervisorIrqEnableBits = irqEnableBits.filter(([, name]) => name.startsWith('S'));
const supervisorIrqDelegationBits = supervisorIrqBits.map(([bit, name]) => [bit, name.slice(0, -1)]);
const supervisorStatusBits = [[1, 'SIE'], [5, 'SPIE'], [18, 'SUM'], [19, 'MXR']];
const machineStatusBits = [[3, 'MIE'], [7, 'MPIE'], [17, 'MPRV'], [20, 'TVM'], ...supervisorStatusBits];
const counterBits = [[0, 'cycle'], [1, 'time'], [2, 'instret']];
const factsToDisplay = [
    ['PC', 'pc'], ['机器码', 'insn'], ['rs1 锁存值', 'rs1_value', true],
    ['rs2 锁存值', 'rs2_value', true], ['立即数', 'imm', true], ['CSR 地址', 'csr_addr'],
    ['执行结果', 'result', true],
    ['EX 剩余拍数', 'ex_cycles_left'], ['虚拟地址', 'va'], ['物理地址', 'pa'],
    ['异常原因码', 'cause'], ['tval', 'tval', true]
];
const marks = new Map();
const programViews = new Map();
const programGroupOptions = new Map();
let trace;
let snapshot;
let programView;
let programImage;
let xlen = 0;
let importController;
let userSourceController;
let cycleRequest;
let overviewController;
let csrRequest;
let shownCsr;
let traceName = '';
let traceComplete = false;
let cycle = 1;
let cycleEditing = false;
let selected = null;
let playing = false;
let timer = null;
let shownCallStack = '';
const callEntryLabels = {call: '调用', trap: '陷阱', mret: 'mret', sret: 'sret'};

function formatValue(hex) {
    const value = BigInt(hex);
    if (numberControl.value === 'signed') return BigInt.asIntN(xlen, value).toString();
    const word = BigInt.asUintN(xlen, value);
    if (numberControl.value === 'unsigned') return word.toString();
    return '0x' + word.toString(16).padStart(xlen / 4, '0');
}

function programGroupLabel(group) {
    if (group === 0) return '直接寻址';
    if (group === rvtUnknownGroup) return '上下文未确认';
    if (group === 'image') return '导入镜像';
    if (group === 'all') return '全部地址空间';
    const root = BigInt(group - 1) << 12n;
    return 'Sv39 · 页表根 0x' + root.toString(16);
}

function updateProgramOptions() {
    if (programGroupOptions.size === trace.instructionGroups.size) return;
    for (const group of trace.instructionGroups.keys()) {
        if (programGroupOptions.has(group)) continue;
        const option = document.createElement('option');
        option.value = String(group);
        option.textContent = programGroupLabel(group);
        programGroup.append(option);
        programGroupOptions.set(group, option);
    }
}

function readProgramImage(buffer, name, source) {
    const words = new Map();
    for (const [pc, insn] of readRiscvProgram(buffer, source.xlen, source.firstPc)) {
        rvtCollectInstruction(words, rvtPcKey(pc), insn);
    }
    return {words, name, revision: -1, group: 'image'};
}

function imageProgramGroup() {
    if (!programImage) return undefined;
    if (programImage.revision === trace.instructionCount) return programImage.group;
    programImage.revision = trace.instructionCount;
    let owner = 'image';
    for (const [group, {words}] of trace.instructionGroups) {
        if (group === rvtUnknownGroup) continue;
        let matches = false;
        for (const [pc, insn] of words) {
            if (!programImage.words.has(pc)) continue;
            if (insn instanceof Set || !rvtHasInstruction(programImage.words, pc, insn)) {
                matches = false;
                break;
            }
            matches = true;
        }
        if (!matches) continue;
        if (owner !== 'image') {
            owner = 'image';
            break;
        }
        owner = group;
    }
    programImage.group = owner;
    return owner;
}

function instructionKey(group, address, insn) {
    return group + '/' + address + '/' + insn;
}

function collectProgramRows(rows, group, words) {
    const label = programGroupLabel(group);
    for (const [addressKey, variants] of words) {
        const pc = BigInt(addressKey);
        const address = wordHex(pc);
        for (const word of variants instanceof Set ? variants : [variants]) {
            const insn = '0x' + word.toString(16).padStart(8, '0');
            const key = instructionKey(group, address, insn);
            if (!rows.has(key)) rows.set(key, {pc, word, address, label});
        }
    }
}

function listingFor(group) {
    const traceGroup = trace.instructionGroups.get(group);
    const revision = group === 'all' ? trace.instructionCount : traceGroup?.count ?? 0;
    const imageGroup = group === 'image' ? 'image' : imageProgramGroup();
    const image = programImage && (group === 'all' || group === 'image' || group === imageGroup)
        ? programImage.words : null;
    const cached = programViews.get(group);
    if (cached?.revision === revision && cached.image === image &&
        cached.imageGroup === imageGroup) {
        if (cached !== programView) {
            programViews.delete(group);
            programViews.set(group, cached);
        }
        return cached;
    }

    const rows = new Map();
    if (group === 'all') {
        for (const [id, {words}] of trace.instructionGroups) collectProgramRows(rows, id, words);
    } else if (traceGroup) {
        collectProgramRows(rows, group, traceGroup.words);
    }
    if (image) collectProgramRows(rows, imageGroup, image);
    const lines = Array.from(rows.values()).sort((a, b) =>
        a.pc === b.pc ? a.word - b.word : a.pc < b.pc ? -1 : 1);
    for (const [index, instruction] of lines.entries()) instruction.index = index;
    const listing = {group, revision, image, imageGroup, lines, rows};
    programViews.delete(group);
    programViews.set(group, listing);
    if (programViews.size > 8) programViews.delete(programViews.keys().next().value);
    return listing;
}

function instructionFor(stage) {
    return stage && programView?.rows.get(instructionKey(stage.group, stage.pc, stage.insn));
}

function instructionText(instruction) {
    return instruction.text ??= disassembleRiscv(instruction.word, instruction.pc, xlen);
}

function assembly(info) {
    const instruction = instructionFor(info);
    if (instruction) return instructionText(instruction);
    return info ? (info.assembly ??= disassembleRiscv(Number(info.insn), BigInt(info.pc), xlen)) : '—';
}

function Pipeline({frame, control, predictionMode, selected, onSelect}) {
    return stageNames.map(name => {
        const info = frame.stages[name];
        const state = stageState(frame, name, control);
        const fetch = name === 'IF' ? frame.branch?.fetch : null;
        const resolve = name === 'EX' ? frame.branch?.resolve : null;
        const outcome = fetch ? 'fetch' : resolve ? branchOutcome(resolve) : undefined;
        const label = fetch && (predictionMode === 'none' || fetch.kind === 'jalr') ? '顺序' :
            branchStageLabels[outcome] ?? (name === 'ID' && state === 'waiting' ? '等待写回' : stateLabels[state]);
        const instruction = assembly(info);
        const pc = info ? '0x' + BigInt(info.pc).toString(16) : '';
        return h('button', {
            key: name, class: 'stage', type: 'button', 'data-stage': name, 'data-state': state, 'data-branch': outcome,
            'aria-pressed': name === selected, 'aria-controls': 'stage-details', 'aria-haspopup': 'dialog',
            onClick: () => onSelect(name)
        },
            h('span', {class: 'module'}, h('strong', {title: termTitle(name)}, name),
                h('span', {class: 'state'}, label)),
            h('code', {class: 'assembly', title: info ? instruction : ''}, instruction),
            h('code', {class: 'stage-pc', title: info?.pc ?? ''}, pc)
        );
    });
}

function Registers({values, written}) {
    return Array.from(values, (value, rd) => {
        const text = formatValue(value);
        return h('div', {key: rd, class: 'register', 'data-written': rd === written},
            h('span', {class: 'register-name'}, 'x' + rd),
            h('code', {title: text}, text)
        );
    });
}

function ProgramRow({index, address, instruction, group, occupied, selected, count}) {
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
        h('code', null, instruction, group && h('span', {class: 'program-row-group muted'}, group))
    );
}

function renderProgram() {
    if (!programView || programScroll.hidden) return;
    const {group, lines} = programView;
    if (!lines.length) {
        programRows.style.top = '0';
        render(h('div', {class: 'program-empty'}, '此地址空间暂无指令记录'), programRows);
        return;
    }
    const first = Math.max(0, Math.floor(programScroll.scrollTop / rowHeight) - 4);
    const end = Math.min(lines.length, first + Math.ceil(programScroll.clientHeight / rowHeight) + 8);
    const visible = [];
    for (let index = first; index < end; index += 1) {
        const instruction = lines[index];
        visible.push(h(ProgramRow, {
            key: index, index, address: instruction.address, instruction: instructionText(instruction),
            group: group === 'all' ? instruction.label : null,
            occupied: marks.get(index) ?? [], selected, count: lines.length
        }));
    }
    programRows.style.top = first * rowHeight + 'px';
    render(visible, programRows);
}

function updateProgram(frame, locate, onlyIfChanged = false) {
    updateProgramOptions();
    const stage = frame.stages[selected ?? 'IF'] ?? stageNames.map(name => frame.stages[name]).find(Boolean);
    const choice = programGroup.value;
    const group = choice === 'follow' ? (stage?.group ?? frame.group) :
        programGroupOptions.has(Number(choice)) ? Number(choice) : choice;
    const listing = listingFor(group);
    if (onlyIfChanged && listing === programView) return;
    if (listing !== programView) {
        if (programView?.group !== group) programScroll.scrollTop = 0;
        programView = listing;
        byId('program-space').style.height = listing.lines.length * rowHeight + 'px';
        programSource.textContent = programGroupLabel(group) + (listing.image ? ' · ' + programImage.name : '');
    }
    marks.clear();
    for (const name of stageNames) {
        const info = frame.stages[name];
        const instruction = instructionFor(info);
        if (!instruction) continue;
        const sameRow = marks.get(instruction.index) ?? [];
        sameRow.push({name, state: info.state});
        marks.set(instruction.index, sameRow);
    }
    const target = instructionFor(stage)?.index;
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

function branchOutcome(resolve) {
    if (resolve.kind !== 'branch') return 'jump';
    return resolve.miss ? 'miss' : 'hit';
}

function counterLabel(mode, value) {
    return value.toString(2).padStart(mode === '2bit' ? 2 : 1, '0');
}

function branchIndex(pc) {
    return Number((BigInt(pc) >> 2n) & 255n);
}

function branchLookup(mode, {pc, counter}) {
    return '索引 ' + branchIndex(pc) + ' · 状态 ' + counterLabel(mode, counter);
}

function branchTraining(mode, {pc, from, to}) {
    return '索引 ' + branchIndex(pc) + ' · ' + counterLabel(mode, from) + ' → ' + counterLabel(mode, to);
}

function branchAppearance(mode, counter) {
    const twoBit = mode === '2bit';
    return {
        'data-predict': counter >= (twoBit ? 2 : 1) ? 'taken' : 'sequential',
        'data-strong': twoBit && (counter === 0 || counter === 3) ? '' : undefined
    };
}

function BranchTransition({mode, from, to, retire}) {
    const loop = from === to;
    const taken = to > from || (loop && from > 0);
    const current = retire?.from === from && retire.to === to && retire.taken === taken;
    const title = counterLabel(mode, from) + ' → ' + counterLabel(mode, to) + (current ? ' · 本拍更新' : '');
    const outline = loop
        ? 'M3 6 H9 A12 12 0 0 1 9 30 H8 V34 L2 28 L8 22 V25 H9 A7 7 0 0 0 9 11 H3 Z'
        : 'M2 5 H14 V2 L22 7 L14 12 V9 H2 Z';
    return h('span', {class: loop ? 'branch-transition branch-state-loop' : 'branch-transition',
        role: 'img', title, 'aria-label': title, 'data-from': from, 'data-to': to,
        'data-taken': taken, 'data-current': current ? '' : undefined},
        h('svg', {class: loop ? 'branch-loop-arrow' : undefined, viewBox: loop ? '0 0 24 36' : '0 0 24 14',
            fill: 'none', stroke: 'currentColor', 'stroke-linejoin': 'round', 'aria-hidden': 'true'},
            h('path', {d: outline, transform: taken ? undefined : 'translate(24 0) scale(-1 1)'})));
}

function BranchMachine({mode, states, state, retire}) {
    const last = states.length - 1;
    return h('div', {class: 'branch-fsm', role: 'group', 'aria-label': '分支预测计数器状态机'},
        h(BranchTransition, {mode, from: 0, to: 0, retire}),
        states.map((label, index) => {
            const counter = counterLabel(mode, index);
            const active = index === state.counter;
            let title = counter + ' · ' + label;
            if (active) title += state.index === null ? ' · 初始状态' : ' · 最近退休的分支 · 索引 ' + state.index;
            return h(Fragment, {key: index},
                index > 0 && h('div', {class: 'branch-edge'},
                    h(BranchTransition, {mode, from: index - 1, to: index, retire}),
                    h(BranchTransition, {mode, from: index, to: index - 1, retire})
                ),
                h('div', {class: 'branch-state', 'data-state-index': index, title,
                    ...branchAppearance(mode, index),
                    'data-current': active ? '' : undefined, 'aria-current': active ? 'true' : undefined},
                    h('code', {class: 'branch-state-index'}, counter),
                    h('span', null, label)
                )
            );
        }),
        h(BranchTransition, {mode, from: last, to: last, retire})
    );
}

function BranchPanel({mode, policy, stats, state, retire}) {
    const accuracy = stats?.branches ? (100 * (stats.branches - stats.misses) / stats.branches).toFixed(1) + '%' : '—';
    return h(Fragment, null,
        h('div', {class: 'branch-head'},
            h('h2', {id: 'branch-title'}, '分支预测'),
            h('span', {class: 'branch-policy', title: mode}, policy.label),
            policy.states && h('button', {id: 'open-branch-table', class: 'branch-table-button', type: 'button',
                'aria-haspopup': 'dialog', 'aria-controls': 'branch-table-dialog', onClick: openBranchTable},
                '预测表', h('code', {id: 'branch-current-index'}, '表项 ' + (state.index ?? '—'))),
            stats && h('span', {class: 'branch-stats', title: '仅统计已退休的条件分支'},
                '条件分支 ', stats.branches.toLocaleString(), ' · 误预测 ', stats.misses.toLocaleString(), ' · 命中率 ', accuracy)
        ),
        policy.states ? h(BranchMachine, {mode, states: policy.states, state, retire})
            : h('p', {class: 'branch-rule'}, policy.rule)
    );
}

function BranchTable({mode, table, states, activeIndex}) {
    return h(Fragment, null,
        h('div', {class: 'branch-legend'}, states.map((label, counter) =>
            h('span', {key: counter, class: 'branch-key', ...branchAppearance(mode, counter)},
                counterLabel(mode, counter) + ' ' + label))),
        h('div', {class: 'branch-grid', role: 'list'}, Array.from(table, (counter, index) => {
            const description = '表项 ' + index + ' · ' + counterLabel(mode, counter) + ' ' + states[counter];
            const active = index === activeIndex;
            return h('span', {key: index, class: 'branch-cell', role: 'listitem', title: description,
                'aria-label': description, 'aria-current': active ? 'true' : undefined,
                'data-index': index, 'data-counter': counter, 'data-current': active ? '' : undefined,
                ...branchAppearance(mode, counter)}, index);
        }))
    );
}

function showBranchTable(cycle, state) {
    const mode = trace.branchPrediction;
    const table = trace.branchTableAt(cycle);
    branchTableCurrent.textContent = state.index === null ? '初始状态' :
        '表项 ' + state.index + ' · ' + counterLabel(mode, state.counter);
    render(h(BranchTable, {mode, table, states: branchPolicies[mode].states, activeIndex: state.index}), branchTableBody);
}

function openBranchTable() {
    showBranchTable(cycle, trace.branchStateAt(cycle));
    branchTableDialog.showModal();
    branchTableBody.scrollTop = 0;
    branchTableBody.querySelector('.branch-cell[data-current]')?.scrollIntoView({block: 'nearest'});
}

function showBranch(frame) {
    const mode = trace.branchPrediction;
    const policy = branchPolicies[mode];
    branchTab.hidden = !policy;
    if (!policy) {
        if (!branchPanel.hidden) {
            branchPanel.hidden = true;
            render(null, branchPanel);
        }
        if (workspace.dataset.view === 'predictor') selectWorkspaceView('inspector');
        return;
    }
    branchPanel.hidden = false;
    const state = trace.branchStateAt(frame.cycle);
    render(h(BranchPanel, {
        mode, policy, stats: trace.branchStatsAt(frame.cycle), state, retire: frame.branch?.retire
    }), branchPanel);
    if (branchTableDialog.open) showBranchTable(frame.cycle, state);
}

function CallStack({views}) {
    return h('ol', {class: 'callstack-list'},
        views.map((view, index) => {
            const primary = view.locations?.[0];
            const inlined = view.locations && view.locations.length > 1 ? view.locations : null;
            const name = primary?.name || view.site?.pc || '未知位置';
            const location = primary ? primary.file.path + ':' + primary.line : '';
            const mode = privilege[view.priv] ?? '';
            const title = [];
            title.push('特权级 ' + (mode || '未知'));
            if (view.site) title.push('指令 ' + view.site.pc + ' · ' + view.site.insn);
            if (view.entry?.site) title.push('进入位置 ' + view.entry.site.pc);
            if (view.locations) title.push(view.locations.map(item =>
                (item.name || '?') + ' · ' + item.file.path + ':' + item.line).join(' → '));
            return h('li', {
                key: index, class: 'callstack-frame', 'data-depth': index,
                'data-current': index === views.length - 1,
                'data-entry': view.entry?.kind ?? 'root',
                'data-privilege': mode || undefined, title: title.join('\n')
            },
                h('span', {class: 'callstack-mark', 'aria-hidden': 'true'}, index === 0 ? '●' : '›'),
                h('strong', {class: 'callstack-name'}, name),
                location && h('span', {class: 'callstack-location'}, location),
                inlined && h('span', {class: 'callstack-inline'}, '+' + (inlined.length - 1)),
                view.entry?.kind && view.entry.kind !== 'call' &&
                    h('span', {class: 'callstack-kind'}, callEntryLabels[view.entry.kind] ?? view.entry.kind)
            );
        })
    );
}

function showCallStack(frame) {
    if (!trace?.callStackAt) return;
    const stack = trace.callStackAt(frame.cycle);
    const info = frame.stages.WB ?? frame.stages.IF;
    const views = stack.frames.map(item => ({
        ...item,
        locations: sourceReplay.resolveSite(item.site, frame, info?.group)
    }));
    const signature = views.map(view => [
        view.site?.pc, view.site?.insn, view.entry?.kind, view.entry?.site?.pc, view.priv,
        view.locations?.map(location =>
            location.name + ':' + location.file.path + ':' + location.line).join(',')
    ].join('|')).join('/') + '/' + (stack.event ?? '');
    if (signature === shownCallStack) return;
    shownCallStack = signature;
    const hasSite = views.some(view => view.site);
    if (!hasSite) {
        render(null, callstack);
        callstackEmpty.hidden = false;
        callstackEmpty.textContent = '本拍尚无已退休指令，调用栈将在首条指令退休后出现。';
        callstackSummary.textContent = '';
        return;
    }
    callstackEmpty.hidden = true;
    render(h(CallStack, {views}), callstack);
    callstack.scrollLeft = callstack.scrollWidth;
    const unresolved = views.filter(view => !view.locations).length;
    const suffix = stack.event ? ' · ' + (callEntryLabels[stack.event] ?? stack.event) : '';
    callstackSummary.textContent = views.length + ' 层' +
        (unresolved ? ' · ' + unresolved + ' 层未匹配源码' : '') + suffix;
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
        const branch = frame.branch?.resolve;
        const reason = branch?.kind === 'branch' && branch.miss ? '分支误预测' :
            frame.redirect === 'EX' ? '分支或跳转' : '提交侧重定向';
        text = reason +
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
    return fields.map(([label, value]) =>
        h('div', {key: label, class: 'fact'},
            h('dt', null, label),
            h('dd', null, h('code', null, value))
        )
    );
}

function showDetails(frame, control) {
    if (selected === null) return;

    const info = frame.stages[selected];
    const state = stateLabels[stageState(frame, selected, control)];
    const instruction = selected + ' · ' + (info ? assembly(info) : state);
    detailTitle.textContent = instruction;
    detailTitle.title = instruction;
    const fields = [['阶段状态', state]];
    if (selected === 'IF') fields.push(['待取指 PC', frame.pc], ['下一拍 PC', frame.next_pc]);
    else if (info) fields.push(['指令 PC', info.pc]);
    const mode = trace.branchPrediction;
    const {fetch, resolve, retire} = frame.branch ?? {};
    if (selected === 'IF' && fetch) {
        fields.push(['预测次址', fetch.predicted]);
        if (fetch.counter != null) fields.push(['预测器读取', branchLookup(mode, fetch)]);
    } else if (selected === 'EX' && resolve) {
        fields.push(['预测次址', resolve.predicted], ['实际次址', resolve.actual]);
        if (resolve.kind === 'branch') fields.push(['分支预测', resolve.miss ? '误预测' : '命中']);
        if (resolve.counter != null) fields.push(['取指时的计数器', branchLookup(mode, resolve)]);
    } else if (selected === 'WB' && retire?.from != null) {
        fields.push(['预测器更新', branchTraining(mode, retire)]);
    }
    if (info) {
        fields.push(['取指地址空间', programGroupLabel(info.group)]);
        fields.push(['取指特权级', privilege[frame.fetchPriv] ?? '上下文未确认']);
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

function bitSet(word, bit) {
    return Boolean(word & (1n << BigInt(bit)));
}

function wordHex(word) {
    return '0x' + word.toString(16).padStart(xlen / 4, '0');
}

function termTitle(name, note = csrFields[name]) {
    const fullName = termNames[name];
    if (!fullName) return note ?? name;
    return note && note !== name ? fullName + ' · ' + note : fullName;
}

function ControlChip({label, active, title, privilegeMode}) {
    const description = termTitle(label, title);
    return h('span', {class: 'control-chip', 'data-active': active, 'data-privilege': privilegeMode, role: 'img',
        'aria-label': description, title: description}, label);
}

function FlagChips({word, fields, values}) {
    return h('span', {class: 'control-chipset'},
        fields.map(([bit, label]) => {
            const active = bitSet(word, bit);
            return h(ControlChip, {key: bit, label, active, title: label + '=' + Number(active)});
        }),
        values?.map(([name, value]) => h('abbr', {key: name, class: 'csr-bit-value',
            title: termTitle(name, termTitle(value))}, name + '=' + value))
    );
}

function CsrInterpretation({name, word}) {
    switch (name) {
    case 'mstatus': case 'sstatus': {
        const machine = name === 'mstatus';
        const values = [['SPP', bitSet(word, 8) ? 'S' : 'U']];
        if (machine) values.unshift(['MPP', privilege[(word >> 11n) & 3n] ?? '保留']);
        return h(FlagChips, {word, fields: machine ? machineStatusBits : supervisorStatusBits, values});
    }
    case 'mie': return h(FlagChips, {word, fields: irqEnableBits});
    case 'mip': return h(FlagChips, {word, fields: irqBits});
    case 'sie': return h(FlagChips, {word, fields: supervisorIrqEnableBits});
    case 'sip': return h(FlagChips, {word, fields: supervisorIrqBits});
    case 'mideleg': return h(FlagChips, {word, fields: supervisorIrqDelegationBits});
    case 'medeleg': {
        const fields = Object.entries(trapNames).filter(([bit]) => bitSet(word, bit));
        return fields.length ? h(FlagChips, {word, fields}) : '无';
    }
    case 'satp': {
        const mode = word >> (xlen === 64 ? 60n : 31n);
        if (mode === 0n) return h(ControlChip, {label: 'Bare', active: false});
        if (xlen === 64 && mode === 8n) {
            const root = (word & ((1n << 44n) - 1n)) << 12n;
            return h('span', {class: 'control-chipset'},
                h(ControlChip, {label: 'Sv39', active: true}),
                h('span', {class: 'csr-bit-value'}, '根页表 ',
                    h('abbr', {title: termTitle('PA')}, 'PA'), ' ', h('code', null, wordHex(root)))
            );
        }
        return h('abbr', {title: termTitle('MODE')}, 'MODE=' + mode);
    }
    case 'mtvec': case 'stvec':
        if (word === 0n) return '未设置';
        return ((word & 3n) === 1n ? 'Vectored' : 'Direct') + ' · 入口 ' + wordHex(word & ~3n);
    case 'mcause': case 'scause': {
        const flag = 1n << BigInt(xlen - 1);
        return word === 0n ? csrFields[name] : causeLabel(word & flag ? 'interrupt' : 'trap', word & (flag - 1n));
    }
    case 'mcounteren': case 'scounteren': return h(FlagChips, {word, fields: counterBits});
    default: return h('span', {class: 'csr-description'}, csrFields[name]);
    }
}

function CsrRows({csr, changed}) {
    return Object.keys(csrFields).map(name => {
        const word = BigInt(csr[name] ?? '0x0');
        const differs = changed.has(name);
        return h('tr', {
            key: name, 'data-csr': name, 'data-changed': differs, tabIndex: -1
        },
            h('th', {scope: 'row', class: 'mono', title: termTitle(name)}, name),
            h('td', {class: 'csr-value'}, h('code', null, wordHex(word))),
            h('td', {class: 'muted'}, h(CsrInterpretation, {name, word}))
        );
    });
}

function revealCsr(name) {
    if (playing) togglePlayback();
    const row = csrRows.querySelector(`[data-csr="${name}"]`);
    csrDetails.open = true;
    const headerHeight = csrScroll.querySelector('thead').offsetHeight;
    csrScroll.scrollTop += row.getBoundingClientRect().top - csrScroll.getBoundingClientRect().top - headerHeight;
    row.scrollIntoView({block: 'nearest', inline: 'nearest'});
    row.focus({preventScroll: true});
}

function CsrChanges({changed, pending}) {
    if (!changed.size) {
        return h('span', {class: 'csr-change-empty'}, pending ? '读取上一拍…' : '无变化');
    }
    return Array.from(changed, name => h('button', {
        key: name, class: 'csr-change mono', type: 'button', 'data-csr-target': name,
        title: termTitle(name), onClick: () => revealCsr(name)
    }, name));
}

function InterruptMatrix({control}) {
    const signals = [
        ['硬件线', irqBits, BigInt(control.irq_lines)],
        ['待处理', irqBits, BigInt(control.csr.mip ?? '0x0')],
        ['使能位', irqEnableBits, BigInt(control.csr.mie ?? '0x0')]
    ];
    return h('table', {class: 'irq-matrix', 'aria-label': '中断信号'},
        h('thead', null, h('tr', null,
            h('th', {scope: 'col'}, '中断'),
            irqBits.map(([bit, name]) => h('th', {key: name, scope: 'col',
                title: termTitle(name, irqDescriptions[bit] + '中断')}, name))
        )),
        h('tbody', null, signals.map(([label, fields, word]) => h('tr', {key: label},
            h('th', {scope: 'row'}, label),
            fields.map(([bit, name]) => {
                const active = bitSet(word, bit);
                const title = termTitle(name, name + ' · ' + label + '=' + Number(active));
                return h('td', {key: name}, h('span', {
                    class: 'irq-light', 'data-active': active, role: 'img', 'aria-label': title, title
                }));
            })
        )))
    );
}

function ControlState({frame}) {
    const {control, trap, priv} = frame;
    const {reservation} = control;
    const fields = [
        ['特权级', h('span', {class: 'control-chipset'}, Object.entries(privilege).map(([value, label]) => {
            const active = Number(value) === priv;
            return h(ControlChip, {key: label, label, active, privilegeMode: label,
                title: label + ' 模式' + (active ? ' · 当前' : '')});
        }))],
        ['设备 time', h('code', {class: 'control-code'}, BigInt(control.time).toString())],
        ['LR/SC 保留', h(Fragment, null,
            h(ControlChip, {label: reservation ? '有效' : '空闲', active: Boolean(reservation)}),
            reservation && h('code', {class: 'control-code reservation-address'},
                reservation.pa + ' · ' + reservation.width + ' 字节'))]
    ];
    if (control.tlb_generation !== undefined) {
        fields.push(['TLB 世代', h('code', {class: 'control-code'}, BigInt(control.tlb_generation).toString())]);
    }
    if (trap) {
        fields.push([trap.type === 'interrupt' ? '中断恢复 PC' : '异常指令 PC',
            h('code', {class: 'control-code'}, trap.pc)]);
    }
    return h(Fragment, null,
        h('dl', {class: 'control-metrics'}, fields.map(([label, value]) => {
            const term = label.split(' ').find(part => termNames[part]);
            return h('div', {key: label, class: 'control-metric'},
                h('dt', {title: term && termTitle(term)}, label), h('dd', null, value));
        })),
        h(InterruptMatrix, {control})
    );
}

function showControl(frame) {
    render(h(ControlState, {frame}), controlFacts);
    showCsr();
}

function renderCsr(csr, previous, pending = false) {
    // Most cycles leave all CSR rows unchanged, even during playback.
    const signature = JSON.stringify([xlen, csr, previous, pending]);
    if (shownCsr === signature) return;
    shownCsr = signature;
    const changed = new Set(previous ? Object.keys(csrFields).filter(name =>
        BigInt(previous[name] ?? '0x0') !== BigInt(csr[name] ?? '0x0')) : []);
    csrPanel.toggleAttribute('data-changed', changed.size > 0);
    render(h(CsrRows, {csr, changed}), csrRows);
    render(h(CsrChanges, {changed, pending}), csrChanges);
}

async function showCsr() {
    csrRequest?.abort();
    csrRequest = undefined;
    const source = trace;
    const {frame} = snapshot;
    const prior = frame.cycle - 1;
    let request;
    try {
        if (prior && !source.isPrepared(prior)) {
            renderCsr(frame.control.csr, undefined, true);
            request = new AbortController();
            csrRequest = request;
            await source.prepare(prior, {signal: request.signal});
            if (request.signal.aborted || trace !== source || snapshot.frame !== frame) return;
        }
        const previous = prior ? source.frameAt(prior).control.csr : undefined;
        renderCsr(frame.control.csr, previous);
    } catch (error) {
        if (error.name !== 'AbortError' && trace === source && snapshot.frame === frame) reportTraceError(error);
    } finally {
        if (csrRequest === request) csrRequest = undefined;
    }
}

function readSnapshot(source, target) {
    return {
        frame: source.frameAt(target),
        values: source.registersAt(target)
    };
}

function updatePlaybackControls() {
    const count = trace.cycleCount;
    cycleControl.max = count;
    cycleControl.disabled = count <= 1;
    play.disabled = traceComplete && count <= 1;
    previous.disabled = cycle === 1;
    next.disabled = cycle === count;
    const digits = String(count).length;
    cycleTarget.style.setProperty('--cycle-width', Math.max(3, digits + Math.floor((digits - 1) / 3)) + 'ch');
    if (!cycleEditing) cycleTarget.value = cycle;
    position.textContent = '/ ' + count + (traceComplete ? '' : '…');
}

function showListing(frame, locate = follow.checked) {
    if (sourcePanel.hidden) updateProgram(frame, locate);
    else if (!tabsViewport.matches || workspace.dataset.view === 'listing') sourceReplay.show(frame, selected);
}

function selectListingMode(mode) {
    const source = mode === 'source';
    sourcePanel.hidden = !source;
    programScroll.hidden = programSource.hidden = assemblyTools.hidden = source;
    for (const button of listingSwitch.querySelectorAll('button')) {
        button.setAttribute('aria-pressed', button.dataset.mode === mode);
    }
}

const terminalDialog = byId('terminal');
const terminalButton = byId('open-terminal');
let terminalReplay;

function showTerminal() {
    if (!terminalDialog.open) return;
    byId('terminal-cycle').textContent = '周期 ' + cycle;
    const state = terminalReplay.seek(cycle);
    if (!state) return;
    const screen = byId('terminal-screen');
    const atBottom = screen.scrollHeight - screen.clientHeight - screen.scrollTop <= 2;
    const cursor = document.createElement('span');
    cursor.className = 'terminal-cursor';
    cursor.setAttribute('aria-hidden', 'true');
    screen.replaceChildren(state.output.slice(0, state.cursor), cursor, state.output.slice(state.cursor));
    if (atBottom) screen.scrollTop = screen.scrollHeight;
    byId('terminal-input').textContent = state.input || '—';
}

const terminalHeader = terminalDialog.querySelector('.dialog-head');
let terminalDrag;

function positionTerminal(left, top) {
    const {clientWidth, clientHeight} = document.documentElement;
    terminalDialog.style.left = Math.max(0, Math.min(left, clientWidth - terminalDialog.offsetWidth)) + 'px';
    terminalDialog.style.top = Math.max(0, Math.min(top, clientHeight - terminalDialog.offsetHeight)) + 'px';
}

function fitTerminal() {
    if (!terminalDialog.open) return;
    const {left, top} = terminalDialog.getBoundingClientRect();
    positionTerminal(left, top);
}

terminalHeader.addEventListener('pointerdown', event => {
    if (event.button !== 0 || !event.isPrimary || event.target.closest('button')) return;
    const {left, top} = terminalDialog.getBoundingClientRect();
    terminalDrag = {id: event.pointerId, x: event.clientX - left, y: event.clientY - top};
    terminalHeader.setPointerCapture(event.pointerId);
});
terminalHeader.addEventListener('pointermove', event => {
    if (event.pointerId !== terminalDrag?.id) return;
    positionTerminal(event.clientX - terminalDrag.x, event.clientY - terminalDrag.y);
});
terminalHeader.addEventListener('lostpointercapture', () => { terminalDrag = null; });
window.addEventListener('resize', fitTerminal);

terminalButton.addEventListener('click', () => {
    if (terminalDialog.open) return terminalDialog.close();
    terminalDialog.show();
    terminalButton.setAttribute('aria-expanded', 'true');
    showTerminal();
    fitTerminal();
});
terminalDialog.addEventListener('close', () => terminalButton.setAttribute('aria-expanded', 'false'));

function showCycle(locate = follow.checked) {
    const {frame, values} = snapshot;
    const control = frame.control;
    cycleControl.value = cycle;
    updatePlaybackControls();
    cpiChart.showCycle(cycle);
    showTerminal();
    showListing(frame, locate);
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

    render(h(Pipeline, {frame, control, predictionMode: trace.branchPrediction, selected, onSelect: selectStage}), pipeline);
    render(h(Registers, {values, written: frame.write?.rd}), registers);
    showPipelineNotice(frame, control);
    showDetails(frame, control);
    showControl(frame);
    showBranch(frame);
    showCallStack(frame);
}

function pause() {
    playing = false;
    window.clearTimeout(timer);
    timer = null;
    cycleRequest?.abort();
    cycleRequest = undefined;
    play.textContent = '播放';
}

function seek(target) {
    pause();
    void readCycle(target);
    updateTraceStatus();
}

function showLoadProgress({indeterminate = false, value = 0} = {}) {
    if (!loadProgress) return;
    loadProgress.hidden = false;
    loadProgress.dataset.indeterminate = indeterminate ? 'true' : 'false';
    if (indeterminate) {
        loadProgress.removeAttribute('aria-valuenow');
        loadProgress.removeAttribute('aria-valuetext');
        loadProgressBar.style.width = '';
        return;
    }
    const percent = Math.max(0, Math.min(100, value));
    loadProgress.setAttribute('aria-valuenow', String(Math.round(percent)));
    loadProgress.setAttribute('aria-valuetext', Math.round(percent) + '%');
    loadProgressBar.style.width = percent + '%';
}

function hideLoadProgress() {
    if (!loadProgress) return;
    loadProgress.hidden = true;
    delete loadProgress.dataset.indeterminate;
    loadProgress.removeAttribute('aria-valuenow');
    loadProgress.removeAttribute('aria-valuetext');
    loadProgressBar.style.width = '';
}

function updateTraceStatus() {
    if (!trace || importController || importStatus.dataset.error === 'true') return;
    const count = trace.cycleCount.toLocaleString('zh-CN') + ' 拍';
    const waiting = cycleRequest || (playing && cycle === trace.cycleCount && !traceComplete);
    importStatus.textContent = traceName + ' · ' + (waiting ? '缓冲中 · ' : '') +
        (traceComplete ? count : '已读取 ' + count);
}

function reportTraceError(error) {
    importStatus.dataset.error = 'true';
    importStatus.textContent = traceName + ' · ' + error.message;
}

async function readCycle(target) {
    const source = trace;
    const at = Math.max(1, Math.min(target, source.cycleCount));
    let request;
    try {
        if (!source.isPrepared(at)) {
            request = new AbortController();
            cycleRequest = request;
            updateTraceStatus();
            await source.prepare(at, {signal: request.signal});
            if (request.signal.aborted || source !== trace) return false;
        }
        if (snapshot.frame.cycle !== at) snapshot = readSnapshot(source, at);
        cycle = at;
        showCycle();
        if (playing && traceComplete) {
            const ahead = at + 512;
            if (ahead <= source.cycleCount && !source.isPrepared(ahead))
                void source.prepare(ahead).catch(() => {});
        }
        return true;
    } catch (error) {
        if (request?.signal.aborted || source !== trace) return false;
        pause();
        cycleControl.value = cycle;
        reportTraceError(error);
        return false;
    } finally {
        if (request && cycleRequest === request) {
            cycleRequest = undefined;
            updateTraceStatus();
            schedulePlayback();
        }
    }
}

function schedulePlayback(previousTick = performance.now()) {
    if (!playing || timer !== null || cycleRequest) return;
    if (cycle === trace.cycleCount) {
        if (traceComplete) pause();
        updateTraceStatus();
        return;
    }
    // Batch high-speed playback into roughly one update per display frame.
    const period = 1000 / Number(speedControl.querySelector('input:checked').value);
    const now = performance.now();
    const batch = period < 4;
    const deadline = Math.max(now, previousTick + (batch ? 16 : period));
    timer = window.setTimeout(async () => {
        timer = null;
        const elapsed = performance.now() - previousTick;
        const steps = batch ? Math.max(1, Math.floor(elapsed / period)) : 1;
        if (await readCycle(cycle + steps)) {
            schedulePlayback(batch ? previousTick + steps * period : deadline);
        }
    }, deadline - now);
}

async function start() {
    if (traceComplete && trace.cycleCount <= 1) return;
    playing = true;
    play.textContent = '暂停';
    if (traceComplete && cycle === trace.cycleCount && !(await readCycle(1))) return;
    schedulePlayback();
}

function togglePlayback() {
    if (!trace || importController || play.disabled) return;
    if (playing) {
        pause();
        cycleControl.value = cycle;
        updateTraceStatus();
    } else {
        void start();
    }
}

function selectStage(name) {
    selected = name;
    showCycle(true);
    stageDetails.showModal();
    detailScroll.scrollTop = 0;
}

stageDetails.addEventListener('close', () => {
    if (selected === null) return;
    const activeStage = pipeline.querySelector('[aria-pressed="true"]');
    selected = null;
    showCycle(follow.checked);
    activeStage?.focus({preventScroll: true});
});

const viewerHelp = byId('viewer-help');
byId('open-help').addEventListener('click', () => {
    if (playing) pause();
    viewerHelp.showModal();
    viewerHelp.querySelector('.help-body').scrollTop = 0;
});

for (const dialog of [stageDetails, branchTableDialog, viewerHelp]) {
    dialog.addEventListener('click', event => {
        if (event.target === dialog) dialog.close();
    });
}

function selectWorkspaceView(view) {
    workspace.dataset.view = view;
    for (const tab of viewTabs) {
        const active = tab.dataset.view === view;
        tab.setAttribute('aria-selected', active);
        tab.tabIndex = active ? 0 : -1;
    }
    if (view === 'listing') showListing(snapshot.frame);
}

workspaceTabs.addEventListener('click', event => {
    const button = event.target.closest('[data-view]');
    if (button) selectWorkspaceView(button.dataset.view);
});
workspaceTabs.addEventListener('keydown', event => {
    if (event.altKey || event.ctrlKey || event.metaKey || event.shiftKey) return;
    const tabs = viewTabs.filter(tab => tab.getClientRects().length);
    const current = tabs.indexOf(event.target);
    if (current < 0) return;
    const next = {
        ArrowLeft: (current + tabs.length - 1) % tabs.length,
        ArrowRight: (current + 1) % tabs.length,
        Home: 0,
        End: tabs.length - 1
    }[event.key];
    if (next === undefined) return;
    event.preventDefault();
    selectWorkspaceView(tabs[next].dataset.view);
    tabs[next].focus();
});
shortViewport.addEventListener('change', event => {
    if (!event.matches && workspace.dataset.view === 'cpi') selectWorkspaceView('inspector');
});

programScroll.addEventListener('scroll', renderProgram);
window.addEventListener('resize', renderProgram);
tabsViewport.addEventListener('change', () => {
    if (snapshot && !sourcePanel.hidden) showListing(snapshot.frame);
});
listingSwitch.addEventListener('click', event => {
    const button = event.target.closest('[data-mode]');
    if (!button || !snapshot) return;
    selectListingMode(button.dataset.mode);
    showListing(snapshot.frame);
});
follow.addEventListener('change', () => updateProgram(snapshot.frame, follow.checked));
programGroup.addEventListener('change', () => updateProgram(snapshot.frame, follow.checked));
numberControl.addEventListener('change', () => showCycle(false));
cycleControl.addEventListener('input', () => seek(Number(cycleControl.value)));

function resetCycleTarget() {
    cycleEditing = false;
    cycleTarget.value = cycle;
    cycleTarget.setCustomValidity('');
}

cycleTarget.addEventListener('focus', () => {
    cycleEditing = true;
    cycleTarget.select();
});
cycleTarget.addEventListener('input', () => {
    cycleEditing = true;
    cycleTarget.setCustomValidity('');
});
cycleTarget.addEventListener('keydown', event => {
    if (event.key === 'Escape') resetCycleTarget();
});
cycleJump.addEventListener('pointerdown', event => {
    if (event.button === 0 && event.target instanceof HTMLButtonElement && document.activeElement === cycleTarget) {
        event.preventDefault();
    }
});
cycleJump.addEventListener('focusout', event => {
    if (!cycleJump.contains(event.relatedTarget)) resetCycleTarget();
});
cycleJump.addEventListener('submit', event => {
    event.preventDefault();
    if (!trace) return;
    const value = cycleTarget.value.trim();
    const target = /^(?:\d+|\d{1,3}(?:[,，]\d{3})+)$/.test(value) ? Number(value.replace(/[,，]/g, '')) : NaN;
    if (!Number.isSafeInteger(target) || target < 1 || target > trace.cycleCount) {
        cycleTarget.setCustomValidity('请输入 1 到 ' + trace.cycleCount + ' 之间的整数周期。');
        cycleTarget.reportValidity();
        return;
    }
    resetCycleTarget();
    cycleTarget.blur();
    seek(target);
});

function stepPlaybackRate(direction) {
    const rates = Array.from(speedControl.querySelectorAll('input'));
    const index = rates.findIndex(rate => rate.checked);
    const rate = rates[Math.min(rates.length - 1, Math.max(0, index + direction))];
    rate.click();
    if (speedControl.contains(document.activeElement)) rate.focus({preventScroll: true});
}

// Clicking keeps playback shortcuts available. Tab opts back into control navigation.
let pointerPlaybackKeys = false;
const supportsOpenSelect = CSS.supports('selector(select:open)');
document.addEventListener('pointerdown', () => { pointerPlaybackKeys = true; }, {capture: true});
document.addEventListener('keydown', event => {
    if (viewerHelp.open) return;
    const {key, target} = event;
    if (key === 'Tab') {
        pointerPlaybackKeys = false;
        return;
    }
    if (!trace || event.defaultPrevented || event.isComposing || event.altKey || event.metaKey) return;
    const zoom = key === '+' || key === '=' ? 1 : key === '-' ? -1 : 0;
    if (zoom && !event.ctrlKey && target instanceof HTMLElement && !target.isContentEditable &&
        !target.closest('input, textarea, select, dialog') && cpiChart.zoomFromPlayhead(zoom)) {
        event.preventDefault();
        return;
    }
    if (event.shiftKey) return;
    const direction = key === 'ArrowLeft' ? -1 : key === 'ArrowRight' ? 1 : 0;
    if (!direction && (key !== ' ' || event.ctrlKey)) return;
    if (target instanceof HTMLElement &&
        (target.isContentEditable || target.matches('textarea, input[type="text"], input[type="number"]'))) return;
    if (target instanceof HTMLSelectElement &&
        (!pointerPlaybackKeys || (supportsOpenSelect && target.matches(':open')))) return;

    if (event.ctrlKey) {
        event.preventDefault();
        event.stopPropagation();
        stepPlaybackRate(direction);
        return;
    }
    if (!pointerPlaybackKeys && target instanceof Element) {
        if (target.matches('input, [role="slider"], [role="tab"], [role="region"][tabindex]')) return;
        if (key === ' ' && target.closest('button, summary, a[href]')) return;
    }

    event.preventDefault();
    event.stopPropagation();
    if (key === ' ') {
        if (!event.repeat) togglePlayback();
    } else {
        seek(cycle + direction);
    }
}, {capture: true});
previous.addEventListener('click', () => seek(cycle - 1));
next.addEventListener('click', () => seek(cycle + 1));
play.addEventListener('click', togglePlayback);
speedControl.addEventListener('change', () => {
    window.clearTimeout(timer);
    timer = null;
    schedulePlayback();
});

function loadTrace(loaded, name) {
    const first = readSnapshot(loaded, 1);
    overviewController?.abort();
    userSourceController?.abort();
    userSourceController = undefined;
    userSourceButton.removeAttribute('aria-busy');
    void trace?.close();
    snapshot = first;
    trace = loaded;
    terminalReplay = createTerminalReplay(trace.uartEvents);
    terminalButton.disabled = false;
    traceName = name;
    traceComplete = false;
    xlen = trace.xlen;
    cycle = 1;
    resetCycleTarget();
    programView = undefined;
    programImage = undefined;
    programViews.clear();
    for (const option of programGroupOptions.values()) option.remove();
    programGroupOptions.clear();
    programGroup.value = 'follow';
    programImageOption.hidden = true;
    sourceReplay.setBundle(null);
    sourceReplay.setUserSources(null);
    shownCallStack = '';
    render(null, callstack);
    callstackEmpty.hidden = false;
    callstackEmpty.textContent = '等待轨迹数据';
    callstackSummary.textContent = '';
    selectListingMode('assembly');
    selected = null;
    stageDetails.close();
    branchTableDialog.close();
    detailScroll.scrollTop = 0;
    byId('arch').textContent = 'RV' + xlen + 'IMA';
    byId('replay').hidden = false;
    cpiPanel.inert = true;
    cpiPanel.setAttribute('data-pending', '');
    byId('cpi-pending').textContent = '读完轨迹后生成 CPI 概览';
    cpiChart.clear();
    showCycle();
}

function progressTrace(source) {
    if (trace !== source) return;
    updatePlaybackControls();
    updateTraceStatus();
    if (sourcePanel.hidden) updateProgram(snapshot.frame, follow.checked, true);
    schedulePlayback();
}

async function finishTrace(source) {
    try {
        await source.done;
        if (trace !== source) return;
        traceComplete = true;
        progressTrace(source);
        showLoadProgress({indeterminate: true});
        byId('cpi-pending').textContent = '正在生成 CPI 概览';
        const controller = new AbortController();
        overviewController = controller;
        const ready = await cpiChart.load(source, {signal: controller.signal, cycle});
        if (ready && trace === source) {
            cpiPanel.removeAttribute('data-pending');
            cpiPanel.inert = false;
        }
    } catch (error) {
        if (trace !== source) return;
        traceComplete = true;
        byId('cpi-pending').textContent = 'CPI 概览未能生成';
        progressTrace(source);
        reportTraceError(error);
    } finally {
        if (trace === source) hideLoadProgress();
    }
}

async function fetchExample(signal) {
    const root = new URL(exampleButton.dataset.exampleRoot, document.baseURI);
    async function download(name) {
        const response = await fetch(new URL(name, root), {signal});
        if (!response.ok) throw new Error(name + ' 下载失败（HTTP ' + response.status + '）');
        return response;
    }
    const [traceResponse, imageResponse, sourceResponse] = await Promise.all([
        download('donut.rvt'), download('donut.elf'), download('donut.rvs')
    ]);
    const traceLength = Number(traceResponse.headers.get('content-length'));
    return {
        traceFile: {
            name: 'donut.rvt',
            stream: () => traceResponse.body,
            size: Number.isFinite(traceLength) && traceLength > 0 ? traceLength : undefined
        },
        imageFile: new File([await imageResponse.blob()], 'donut.elf'),
        sourceFile: await sourceResponse.blob()
    };
}

async function matchUserSources(source, bundles) {
    const controller = new AbortController();
    const {signal} = controller;
    userSourceController = controller;
    userSourceButton.setAttribute('aria-busy', 'true');
    sourceReplay.setUserSources(null, true, bundles);
    try {
        const resolver = await matchUserSourceBundles(source, bundles, {signal});
        if (!signal.aborted) {
            sourceReplay.setUserSources(resolver, false, bundles);
            if (snapshot) {
                shownCallStack = '';
                showCallStack(snapshot.frame);
            }
        }
    } catch (error) {
        if (!signal.aborted) {
            sourceReplay.setUserSources(null, false, bundles);
            reportTraceError(error);
        }
    } finally {
        if (userSourceController === controller) {
            userSourceController = undefined;
            userSourceButton.removeAttribute('aria-busy');
        }
    }
}

async function importFiles(input) {
    const file = input?.files[0];
    const example = !input;
    const isTrace = example || input === traceInput;
    if (!example && (!file || (!isTrace && !trace))) return;
    const isUserSource = input === userSourceInput;
    const name = example ? 'Donut 示例' : isUserSource ? input.files.length + ' 个用户态源码文件' : file.name;
    importController?.abort();
    const controller = new AbortController();
    const {signal} = controller;
    importController = controller;
    pause();
    exampleButton?.setAttribute('disabled', '');
    if (isTrace) imageButton.disabled = sourceButton.disabled = userSourceButton.disabled = true;
    importStatus.dataset.error = 'false';
    importStatus.textContent = (example ? '正在加载 ' : '正在读取 ') + name;
    showLoadProgress({indeterminate: true});
    let opened;
    try {
        const {traceFile, imageFile, sourceFile} = example ? await fetchExample(signal) : {
            traceFile: isTrace ? file : null,
            imageFile: input === imageInput ? file : null,
            sourceFile: input === sourceInput ? file : null
        };
        if (traceFile) {
            let lastProgress = 0;
            let lastProgressBar = 0;
            const totalBytes = Number.isFinite(traceFile.size) && traceFile.size > 0 ?
                traceFile.size : 0;
            opened = await readRvtTrace(traceFile, {
                signal,
                onProgress(cycles, loadedBytes) {
                    const now = performance.now();
                    if (typeof loadedBytes === 'number' && now - lastProgressBar >= 80) {
                        lastProgressBar = now;
                        if (totalBytes)
                            showLoadProgress({value: Math.min(99, loadedBytes * 100 / totalBytes)});
                        else
                            showLoadProgress({indeterminate: true});
                    }
                    if (opened && !signal.aborted &&
                        (now - lastProgress >= 200 || (playing && timer === null && !cycleRequest))) {
                        lastProgress = now;
                        progressTrace(opened);
                    }
                }
            });
        }
        const source = opened ?? trace;
        const image = imageFile && readProgramImage(await imageFile.arrayBuffer(), imageFile.name, source);
        const bundle = sourceFile && await readSourceBundle(sourceFile, source.xlen);
        let userBundles;
        let userResolver;
        if (isUserSource) {
            const files = Array.from(input.files);
            const mappings = files.filter(item => item.name.toLowerCase().endsWith('.rvsm'));
            const packs = files.filter(item => !mappings.includes(item));
            if (mappings.length > 1 || !packs.length) throw new Error('请选择源码包及至多一个映像映射文件');
            userBundles = new Map();
            for (const pack of packs) {
                signal.throwIfAborted();
                const parsed = await readSourceBundle(pack, source.xlen);
                userBundles.set(parsed.fingerprint, parsed);
            }
            if (mappings.length) userResolver = await readUserSourceMappings(mappings[0], source.xlen, userBundles);
        }
        signal.throwIfAborted();

        if (opened) {
            loadTrace(opened, traceFile.name);
            imageInput.value = sourceInput.value = userSourceInput.value = '';
            void finishTrace(opened);
        }
        if (image) {
            programImage = image;
            programImageOption.hidden = false;
            programViews.clear();
            showCycle(true);
        }
        if (bundle) {
            sourceReplay.setBundle(bundle);
            sourceInput.value = '';
            selectListingMode('source');
            selectWorkspaceView('listing');
            if (snapshot) {
                shownCallStack = '';
                showCallStack(snapshot.frame);
            }
        }
        if (userBundles) {
            userSourceInput.value = '';
            userSourceController?.abort();
            userSourceController = undefined;
            userSourceButton.removeAttribute('aria-busy');
            if (userResolver) {
                sourceReplay.setUserSources(userResolver, false, [...userBundles.values()]);
                if (snapshot) {
                    shownCallStack = '';
                    showCallStack(snapshot.frame);
                }
            } else {
                void matchUserSources(source, [...userBundles.values()]);
            }
            selectListingMode('source');
            selectWorkspaceView('listing');
        }
        if (example) seek(158);
    } catch (error) {
        if (signal.aborted) return;
        controller.abort();
        importStatus.dataset.error = 'true';
        importStatus.textContent = name + ' · ' + error.message;
        if (input) input.value = '';
    } finally {
        if (opened && opened !== trace) void opened.close();
        if (!opened || opened !== trace) hideLoadProgress();
        if (importController === controller) {
            exampleButton?.removeAttribute('disabled');
            imageButton.disabled = sourceButton.disabled = userSourceButton.disabled = !trace;
            importController = null;
            updateTraceStatus();
        }
    }
}

if (exampleButton) {
    exampleButton.hidden = false;
    exampleButton.addEventListener('click', () => importFiles());
}
byId('open-trace').addEventListener('click', () => traceInput.click());
imageButton.addEventListener('click', () => imageInput.click());
sourceButton.addEventListener('click', () => sourceInput.click());
userSourceButton.addEventListener('click', () => userSourceInput.click());
traceInput.addEventListener('change', () => importFiles(traceInput));
imageInput.addEventListener('change', () => importFiles(imageInput));
sourceInput.addEventListener('change', () => importFiles(sourceInput));
userSourceInput.addEventListener('change', () => importFiles(userSourceInput));
window.addEventListener('pagehide', event => {
    if (event.persisted) return;
    pause();
    importController?.abort();
    overviewController?.abort();
    userSourceController?.abort();
    void trace?.close();
});
