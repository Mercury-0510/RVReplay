'use strict';

function sourceIntervalAt(intervals, address) {
    let lo = 0;
    let hi = intervals.length;
    while (lo < hi) {
        const mid = (lo + hi) >>> 1;
        if (intervals[mid].start <= address) lo = mid + 1;
        else hi = mid;
    }
    const interval = intervals[lo - 1];
    return interval && address < interval.end ? interval : null;
}

async function readSourceBundle(file, xlen) {
    const invalid = () => new Error('源码包索引无效');
    const header = new DataView(await file.slice(0, 8).arrayBuffer());
    if (header.byteLength !== 8 || header.getUint32(0, true) !== 0x31535652) {
        throw new Error('需要由 source_map.py 生成的 .rvs 文件');
    }
    const payload = 8 + header.getUint32(4, true);
    if (payload > file.size) throw invalid();
    const index = JSON.parse(await file.slice(8, payload).text());
    if (index?.xlen !== xlen) throw new Error('源码包位宽与轨迹不匹配');
    const limit = 1n << BigInt(xlen);

    function slice(offset, size) {
        if (!Number.isSafeInteger(offset) || !Number.isSafeInteger(size) ||
            offset < 0 || size < 0 || offset + size > file.size - payload) throw invalid();
        return file.slice(payload + offset, payload + offset + size);
    }

    function address(text) {
        if (typeof text !== 'string' || !/^0x[0-9a-f]+$/i.test(text)) throw invalid();
        const value = BigInt(text);
        if (value > limit || value % 4n) throw invalid();
        return value;
    }

    function intervals(entries, convert) {
        let previousEnd = 0n;
        if (!Array.isArray(entries)) throw invalid();
        return entries.map(entry => {
            if (!Array.isArray(entry) || entry.length !== 3) throw invalid();
            const interval = convert(entry);
            if (interval.start < previousEnd || interval.end <= interval.start || interval.end > limit) throw invalid();
            previousEnd = interval.end;
            return interval;
        });
    }

    if (!Array.isArray(index.files) || typeof index.image !== 'string' ||
        !/^[0-9a-f]{64}$/.test(index.sha256)) throw invalid();
    const files = index.files.map(([path, offset, size]) => {
        if (typeof path !== 'string' || !path) throw invalid();
        return {path, bytes: offset === null ? null : slice(offset, size)};
    });
    const segments = intervals(index.segments, ([pc, offset, size]) => {
        const start = address(pc);
        const bytes = slice(offset, size);
        if (size % 4) throw invalid();
        return {start, end: start + BigInt(size), bytes};
    });
    const ranges = intervals(index.ranges, ([first, last, frames]) => {
        if (!Array.isArray(frames) || !frames.length) throw invalid();
        const locations = frames.map(([id, line, name]) => {
            if (!Number.isInteger(id) || !files[id] || !Number.isSafeInteger(line) ||
                line < 1 || typeof name !== 'string') throw invalid();
            return {file: files[id], line, name};
        });
        return {start: address(first), end: address(last), locations};
    });
    const aliases = intervals(index.aliases, ([first, last, link]) => {
        const start = address(first);
        const end = address(last);
        const linked = address(link);
        const segment = sourceIntervalAt(segments, linked);
        if (!segment || linked + end - start > segment.end) throw invalid();
        return {start, end, linked};
    });
    if (!segments.length || !ranges.length) throw invalid();
    await Promise.all(segments.map(async segment => {
        segment.code = new DataView(await segment.bytes.arrayBuffer());
        delete segment.bytes;
    }));

    let lastRange;
    let lastSegment;
    function linkedAddress(target) {
        const alias = aliases.length ? sourceIntervalAt(aliases, target) : null;
        return alias ? alias.linked + target - alias.start : target;
    }

    function matches(target, insn) {
        if (target & 3n) return false;
        if (!lastSegment || target < lastSegment.start || target >= lastSegment.end) {
            lastSegment = sourceIntervalAt(segments, target);
        }
        return Boolean(lastSegment && lastSegment.code.getUint32(Number(target - lastSegment.start), true) === insn);
    }

    function lookupLinked(target, insn) {
        if (!lastRange || target < lastRange.start || target >= lastRange.end) {
            lastRange = sourceIntervalAt(ranges, target);
        }
        return lastRange && matches(target, insn) ? lastRange.locations : null;
    }

    return {
        image: index.image, fingerprint: index.sha256,
        matches: (pc, insn) => matches(linkedAddress(pc), insn),
        lookup: (pc, insn) => lookupLinked(linkedAddress(BigInt(pc)), Number(insn)),
        lookupLinked
    };
}

async function matchUserSourceBundles(trace, bundles, {signal} = {}) {
    const runs = new Map();
    let candidates;
    let firstPc;
    let distinct;
    await trace.scanUserRuns((pc, insn) => {
        if (!candidates) {
            candidates = bundles.slice();
            firstPc = pc;
        }
        distinct ||= pc !== firstPc;
        for (let index = candidates.length - 1; index >= 0; index -= 1) {
            if (!candidates[index].matches(pc, insn)) candidates.splice(index, 1);
        }
    }, (group, start, end) => {
        if (distinct && candidates?.length === 1) {
            let intervals = runs.get(group);
            if (!intervals) runs.set(group, intervals = []);
            intervals.push({start, end, bundle: candidates[0]});
        }
        candidates = undefined;
        distinct = false;
    }, {signal});
    return (frame, info) => {
        const intervals = runs.get(info.group);
        return intervals && sourceIntervalAt(intervals, frame.cycle);
    };
}

async function readUserSourceMappings(file, xlen, bundles) {
    const document = JSON.parse(await file.text());
    const invalid = () => new Error('用户态映像映射无效');
    if (document?.version !== 1 || !Array.isArray(document.epochs)) throw invalid();
    const limit = 1n << BigInt(xlen);
    const groups = new Map();

    function address(text) {
        if (typeof text !== 'string' || !/^0x[0-9a-f]+$/i.test(text)) throw invalid();
        return BigInt(text);
    }

    for (const epoch of document.epochs) {
        if (!epoch || !Number.isSafeInteger(epoch.from) || !Number.isSafeInteger(epoch.to) ||
            epoch.from < 1 || epoch.to <= epoch.from || !Array.isArray(epoch.segments)) throw invalid();
        const root = epoch.root === null ? null : address(epoch.root);
        if (root !== null && (xlen !== 64 || root >= (1n << 56n) || root % 4096n)) throw invalid();
        const group = root === null ? 0 : Number(root >> 12n) + 1;
        const segments = epoch.segments.map(segment => {
            if (!segment || typeof segment.sha256 !== 'string' || !/^[0-9a-f]{64}$/.test(segment.sha256)) {
                throw invalid();
            }
            const start = address(segment.start);
            const end = address(segment.end);
            const link = address(segment.link);
            if (start >= end || end > limit || link + end - start > limit || (start | end | link) & 3n) {
                throw invalid();
            }
            return {start, end, link, bundle: bundles.get(segment.sha256)};
        }).sort((a, b) => a.start < b.start ? -1 : Number(a.start > b.start));
        if (segments.some((part, index) => index && part.start < segments[index - 1].end)) throw invalid();
        let intervals = groups.get(group);
        if (!intervals) groups.set(group, intervals = []);
        intervals.push({start: epoch.from, end: epoch.to, segments});
    }
    for (const intervals of groups.values()) {
        intervals.sort((a, b) => a.start - b.start);
        if (intervals.some((epoch, index) => index && epoch.start < intervals[index - 1].end)) throw invalid();
    }
    return (frame, info) => {
        const intervals = groups.get(info.group);
        const epoch = intervals && sourceIntervalAt(intervals, frame.cycle);
        if (!epoch) return null;
        return sourceIntervalAt(epoch.segments, BigInt(info.pc));
    };
}

const sourceTokens = /(?<comment>\/\/.*|\/\*.*?(?:\*\/|$)|^\s*\* .*)|(?<literal>"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|\b(?:0x[\da-fA-F]+|\d+)\b)|(?<keyword>^\s*#\s*\w+|\b(?:auto|break|case|char|const|continue|default|do|double|else|enum|extern|float|for|goto|if|inline|int|long|register|restrict|return|short|signed|sizeof|static|struct|switch|typedef|union|unsigned|void|volatile|while|_Atomic|_Bool|_Static_assert)\b)/g;

function renderSourceCode(element, line) {
    let offset = 0;
    for (const token of line.matchAll(sourceTokens)) {
        const kind = Object.keys(token.groups).find(key => token.groups[key] !== undefined);
        if (token.index > offset) element.append(line.slice(offset, token.index));
        const span = document.createElement('span');
        span.className = 'source-token-' + kind;
        span.textContent = token[0];
        element.append(span);
        offset = token.index + token[0].length;
    }
    if (offset < line.length) element.append(line.slice(offset));
}

function createSourceReplay(panel) {
    const byId = id => panel.querySelector('#' + id);
    const stagePicker = byId('source-stage');
    const follow = byId('source-follow');
    const inline = byId('source-inline');
    const path = byId('source-path');
    const image = byId('source-image');
    const locationText = byId('source-location');
    const viewport = byId('source-scroll');
    const space = byId('source-space');
    const rows = byId('source-rows');
    const empty = byId('source-empty');
    const emptyTitle = byId('source-empty-title');
    const emptyText = byId('source-empty-text');
    const instruction = byId('source-instruction');
    const status = byId('source-status');
    const rowHeight = parseFloat(getComputedStyle(viewport).getPropertyValue('--source-row-height'));
    const recentFiles = new Map();
    let bundle;
    let userSources;
    let matchingUserSources;
    let userBundles;
    let shownImage;
    let frame;
    let selectedStage;
    let lastInstruction;
    let lastMapping;
    let locations;
    let requestedFile;
    let currentFile;
    let currentLines;
    let activeLine = 0;
    let rendered;

    function message(title, body) {
        viewport.hidden = true;
        empty.hidden = false;
        emptyTitle.textContent = title;
        emptyText.textContent = body;
    }

    function showImage(source) {
        if (source === shownImage) return;
        shownImage = source;
        image.textContent = source?.image ?? '';
        image.title = source ? 'ELF SHA-256 ' + source.fingerprint : '';
    }

    function draw() {
        if (!currentLines || viewport.hidden || !viewport.clientHeight) return;
        const start = Math.max(0, Math.floor(viewport.scrollTop / rowHeight) - 5);
        const end = Math.min(currentLines.length, start + Math.ceil(viewport.clientHeight / rowHeight) + 10);
        if (rendered?.lines === currentLines && rendered.start === start && rendered.end === end) {
            if (activeLine !== rendered.activeLine) {
                rows.children[rendered.activeLine - 1 - start]?.removeAttribute('aria-current');
                rows.children[activeLine - 1 - start]?.setAttribute('aria-current', 'location');
                rendered.activeLine = activeLine;
            }
            return;
        }
        const fragment = document.createDocumentFragment();
        for (let index = start; index < end; index += 1) {
            const row = document.createElement('div');
            row.className = 'source-line';
            if (index + 1 === activeLine) row.setAttribute('aria-current', 'location');
            const number = document.createElement('span');
            number.className = 'source-line-number';
            number.textContent = index + 1;
            const code = document.createElement('code');
            renderSourceCode(code, currentLines[index]);
            row.append(number, code);
            fragment.append(row);
        }
        rows.style.top = start * rowHeight + 'px';
        rows.replaceChildren(fragment);
        rendered = {lines: currentLines, start, end, activeLine};
    }

    function locate() {
        if (follow.checked && activeLine && !viewport.hidden) {
            const top = (activeLine - 1) * rowHeight;
            const visible = viewport.clientHeight;
            if (top < viewport.scrollTop || top + rowHeight > viewport.scrollTop + visible) {
                viewport.scrollTop = Math.max(0, top - Math.floor(visible / rowHeight / 3) * rowHeight);
            }
        }
        draw();
    }

    function showFile(file, lines) {
        if (currentFile !== file) {
            currentFile = file;
            currentLines = lines;
            viewport.hidden = false;
            empty.hidden = true;
            space.style.height = lines.length * rowHeight + 'px';
            viewport.scrollTop = viewport.scrollLeft = 0;
        }
        if (activeLine > lines.length) status.textContent = '源码正文与行号不匹配';
        locate();
    }

    function showLocation() {
        const position = locations?.[Number(inline.value) || 0];
        activeLine = position?.line ?? 0;
        if (!position) {
            draw();
            return;
        }
        const {file, line, name} = position;
        path.textContent = file.path;
        path.title = file.path;
        locationText.textContent = (name ? name + ' · ' : '') + '第 ' + line + ' 行';
        locationText.title = locationText.textContent;
        if (file === requestedFile) {
            if (currentFile === file && currentLines) showFile(file, currentLines);
            return;
        }
        requestedFile = file;
        currentFile = null;
        currentLines = null;
        const known = recentFiles.get(file);
        if (known) {
            recentFiles.delete(file);
            recentFiles.set(file, known);
            showFile(file, known);
            return;
        }
        if (!file.bytes) {
            message('源码正文未随包导入', '用构建 ELF 时的源码目录重新生成回放包，即可显示这一行。');
            return;
        }
        message('正在读取源码', file.path);
        file.bytes.text().then(text => {
            if (requestedFile !== file) return;
            const lines = text.split(/\r\n?|\n/);
            if (lines.length > 1 && lines.at(-1) === '') lines.pop();
            recentFiles.set(file, lines);
            if (recentFiles.size > 4) recentFiles.delete(recentFiles.keys().next().value);
            showFile(file, lines);
        }).catch(() => {
            if (requestedFile === file) message('源码读取失败', file.path);
        });
    }

    function show(nextFrame = frame, selected = selectedStage) {
        frame = nextFrame;
        selectedStage = selected;
        if (panel.hidden || !frame || (!bundle && !userSources && !matchingUserSources)) return;
        const stage = stagePicker.value || selected || 'WB';
        const info = frame.stages[stage];
        const retired = stage !== 'WB' || info?.state === 'retired';
        const eligible = info && retired && frame.fetchPriv !== null && info.group !== rvtUnknownGroup;
        const user = frame.fetchPriv === 0;
        const mapping = user && eligible ? userSources?.(frame, info) : null;
        const source = user ? mapping?.bundle : bundle;
        const key = [stage, frame.fetchPriv, info?.group, info?.state, info?.pc, info?.insn].join('/');
        if (key === lastInstruction && mapping === lastMapping) return;
        lastInstruction = key;
        lastMapping = mapping;
        instruction.textContent = info ? stage + ' · ' + info.pc + '  ' +
            disassembleRiscv(Number(info.insn), BigInt(info.pc), frame.xlen) : stage;
        instruction.title = instruction.textContent;
        const next = eligible && source
            ? mapping?.link === undefined ? source.lookup(info.pc, info.insn)
                : source.lookupLinked(mapping.link + BigInt(info.pc) - mapping.start, Number(info.insn))
            : null;
        const reason = next ? '' : !retired ? '本拍无退休指令' : !info ? '本拍该流水段无指令' :
            user && !source ? (matchingUserSources ? '正在匹配用户态映像' : '用户态程序的映像待识别') :
                '本条指令无匹配的源码行';
        const retained = !info && activeLine > 0 && activeLine <= (currentLines?.length ?? 0);
        panel.toggleAttribute('data-retained', retained);
        status.textContent = retained ? reason + ' · 上次定位' : reason;
        if (retained) return;
        showImage(source);
        if (next !== locations) {
            locations = next;
            inline.hidden = !locations || locations.length < 2;
            inline.replaceChildren(...(locations?.map(({file, line, name}, index) =>
                new Option((name || file.path) + ' · ' + line, index)) ?? []));
            showLocation();
        }
        if (!next) {
            requestedFile = currentFile = currentLines = null;
            path.textContent = '源码';
            path.removeAttribute('title');
            locationText.textContent = locationText.title = '';
            message(reason, '可以切回汇编查看当前指令。');
        }
    }

    function setBundle(next) {
        bundle = next;
        if (!next) stagePicker.value = '';
        frame = selectedStage = undefined;
        lastInstruction = lastMapping = locations = requestedFile = currentFile = currentLines = rendered = null;
        activeLine = 0;
        panel.removeAttribute('data-retained');
        recentFiles.clear();
        rows.replaceChildren();
        inline.hidden = true;
        showImage(next);
        path.textContent = '源码';
        path.removeAttribute('title');
        locationText.textContent = locationText.title = '';
        instruction.textContent = instruction.title = status.textContent = '';
        if (next) message('等待源码位置', '移动时间轴或选择流水段。');
        else message('导入源码包以开始回放', '使用带 DWARF 的 ELF 和同次构建的源码生成 .rvs 文件。');
    }

    stagePicker.addEventListener('change', () => show());
    follow.addEventListener('change', locate);
    inline.addEventListener('change', showLocation);
    viewport.addEventListener('scroll', draw);
    new ResizeObserver(locate).observe(viewport);
    setBundle(null);
    function setUserSources(resolver, pending = false, bundles) {
        userSources = resolver;
        matchingUserSources = pending;
        userBundles = bundles;
        lastInstruction = lastMapping = null;
        if (!bundle && !resolver && !pending) setBundle(null);
        else show();
    }

    function resolveSite(site, frame, group) {
        if (!site?.pc || !site.insn) return null;
        if (bundle) {
            const found = bundle.lookup(site.pc, site.insn);
            if (found) return found;
        }
        if (userSources && frame && group !== undefined && group !== rvtUnknownGroup) {
            const mapping = userSources({cycle: frame.cycle}, {group});
            if (mapping) {
                const found = mapping.link === undefined
                    ? mapping.bundle.lookup(site.pc, site.insn)
                    : mapping.bundle.lookupLinked(mapping.link + BigInt(site.pc) - mapping.start,
                        Number(site.insn));
                if (found) return found;
            }
        }
        for (const candidate of userBundles ?? []) {
            const found = candidate.lookup(site.pc, site.insn);
            if (found) return found;
        }
        return null;
    }

    return {show, setBundle, setUserSources, resolveSite};
}
