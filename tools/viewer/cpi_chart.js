'use strict';

function createCpiChart(section, onSeek, privilege) {
    const input = section.querySelector('#cpi-window');
    const auto = section.querySelector('#cpi-auto');
    const canvas = section.querySelector('#cpi-plot');
    const output = section.querySelector('#cpi-value');
    const sample = section.querySelector('#cpi-sample');
    const cursor = section.querySelector('#cpi-cursor');
    const point = section.querySelector('#cpi-point');
    const hover = section.querySelector('#cpi-hover');
    const navigator = section.querySelector('#cpi-navigator');
    const viewport = section.querySelector('#cpi-viewport');
    const startHandle = section.querySelector('#cpi-range-start');
    const panHandle = section.querySelector('#cpi-range-pan');
    const endHandle = section.querySelector('#cpi-range-end');
    const overviewCursor = section.querySelector('#cpi-overview-cursor');
    const follow = section.querySelector('#cpi-follow');
    const context = canvas.getContext('2d');
    const plotTitle = canvas.title;
    const tickLabel = new Intl.NumberFormat('zh-CN', {maximumFractionDigits: 8});
    const maxOverviewBuckets = 32768;
    const maxOverviewSamples = 1048576;
    let bucketWidth = 32;
    let sampleStride = 1;
    let trace;
    let building;
    let availableCycles = 0;
    let buckets = [];
    let windowSize = input.valueAsNumber;
    let requestedWindow = windowSize;
    let activeCycle = 1;
    let activeValue = NaN;
    let viewStart = 1;
    let viewCount = 0;
    let plot;
    let panDrag;
    let rangeDrag;

    function retiredInWindow(cycle) {
        return trace.retiredAt(cycle) - trace.retiredAt(cycle - windowSize);
    }

    function valueAt(cycle) {
        const retired = retiredInWindow(cycle);
        return retired > 0 ? windowSize / retired : NaN;
    }

    function xAt(cycle) {
        if (viewCount === 1) return (plot.left + plot.right) / 2;
        return plot.left + (cycle - viewStart) * (plot.right - plot.left) / (viewCount - 1);
    }

    function yAt(value) {
        return plot.bottom - (value - plot.min) * (plot.bottom - plot.top) / (plot.max - plot.min);
    }

    function tickStep(minimum) {
        const unit = 10 ** Math.floor(Math.log10(minimum));
        return [1, 2, 5, 10].find(multiple => multiple * unit >= minimum) * unit;
    }

    function inView(cycle) {
        return cycle >= viewStart && cycle < viewStart + viewCount;
    }

    function moveCursor() {
        const beforeWindow = activeCycle <= windowSize;
        overviewCursor.hidden = !availableCycles;
        if (!overviewCursor.hidden) {
            navigator.style.setProperty('--cpi-position',
                Math.max(0, activeCycle - windowSize - 1) / Math.max(1, availableCycles - 1));
        }
        const visible = plot && (beforeWindow || inView(activeCycle));
        cursor.hidden = !visible;
        point.hidden = !visible || !Number.isFinite(activeValue) || activeValue < plot.min || activeValue > plot.max;
        if (!visible) return;
        const x = (beforeWindow ? plot.left : xAt(activeCycle)) + 'px';
        cursor.style.left = x;
        if (!point.hidden) {
            point.style.left = x;
            point.style.top = yAt(activeValue) + 'px';
        }
    }

    function showCycle(cycle) {
        const changed = cycle !== activeCycle;
        activeCycle = cycle;
        if (!trace || cycle < 1 || cycle > trace.cycleCount) return;
        const retired = cycle > windowSize ? retiredInWindow(cycle) : 0;
        activeValue = retired > 0 ? windowSize / retired : NaN;
        output.textContent = Number.isFinite(activeValue) ? activeValue.toFixed(2) : '—';
        const mode = privilege[trace.privilegeAt(cycle)] ?? '';
        if (output.dataset.privilege !== mode) {
            output.dataset.privilege = point.dataset.privilege = mode;
        }
        if (cycle <= windowSize) {
            sample.textContent = '窗口未满';
        } else {
            const count = Number.isSafeInteger(retired) && retired >= 0 ? retired : '—';
            sample.textContent = windowSize + ' 拍 / ' + count + ' 条退休';
        }
        sample.title = sample.textContent;
        if (changed) followPlayhead();
        moveCursor();
    }

    function tangent(incoming, outgoing) {
        if (!Number.isFinite(incoming)) return outgoing;
        if (!Number.isFinite(outgoing)) return incoming;
        // The harmonic mean keeps the control points within the adjacent values.
        return incoming * outgoing > 0 ? 2 * incoming * outgoing / (incoming + outgoing) : 0;
    }

    function drawSeries(points) {
        const line = new Path2D();
        const dots = new Path2D();
        let previousSlope = 0;
        for (let i = 0; i < points.length; i += 1) {
            const current = points[i];
            if (!current) continue;
            const {cycle, value} = current;
            const previous = points[i - 1];
            const next = points[i + 1];
            const x = xAt(cycle);
            const y = yAt(value);
            if (!previous && !next) {
                dots.rect(x - 1.5, y - 1.5, 3, 3);
                continue;
            }

            const span = previous ? cycle - previous.cycle : 0;
            const incoming = previous ? (value - previous.value) / span : NaN;
            const outgoing = next ? (next.value - value) / (next.cycle - cycle) : NaN;
            const slope = tangent(incoming, outgoing);
            if (!previous) {
                line.moveTo(x, y);
            } else if (previous.value === value) {
                line.lineTo(x, y);
            } else {
                const third = (x - xAt(previous.cycle)) / 3;
                line.bezierCurveTo(x - 2 * third, yAt(previous.value + previousSlope * span / 3),
                    x - third, yAt(value - slope * span / 3), x, y);
            }
            previousSlope = slope;
        }
        context.lineWidth = 1.5;
        context.lineJoin = 'round';
        context.lineCap = 'round';
        context.stroke(line);
        context.fill(dots);
    }

    function seriesColor(style, budget) {
        const fallback = style.getPropertyValue('--muted');
        const colors = Object.fromEntries(Object.entries(privilege).map(([code, name]) =>
            [code, style.getPropertyValue('--privilege-' + name.toLowerCase())]));
        const intervals = Math.min(viewCount, budget) - 1;
        let color = colors[trace.privilegeAt(viewStart)] ?? fallback;
        let gradient;
        // Resolve at most one privilege sample per plotted pixel on an overview.
        // Hard stops halfway between samples preserve the curve shape and mark mode changes.
        for (let i = 1; i <= intervals; i += 1) {
            const cycle = viewStart + Math.round(i * (viewCount - 1) / intervals);
            const next = colors[trace.privilegeAt(cycle)] ?? fallback;
            if (color === next) continue;
            gradient ??= context.createLinearGradient(plot.left, 0, plot.right, 0);
            const offset = (i - 0.5) / intervals;
            gradient.addColorStop(offset, color);
            gradient.addColorStop(offset, next);
            color = next;
        }
        return gradient ?? color;
    }

    function verticalTicks(points) {
        let min = Infinity;
        let max = -Infinity;
        for (const sample of points) {
            if (!sample) continue;
            const {value} = sample;
            min = Math.min(min, value);
            max = Math.max(max, value);
        }
        if (min === Infinity) return [];
        const spread = max - min;
        const padding = spread > 0 ? spread * 0.05 : Math.max(max * 0.05, 0.05);
        const step = tickStep((spread + padding * 2) / 4);
        const low = Math.max(0, Math.floor((min - padding) / step));
        const high = Math.ceil((max + padding) / step);
        return Array.from({length: high - low + 1}, (_, index) => (low + index) * step);
    }

    function scanBucket(source, size, start, end, stride) {
        let low = Infinity;
        let high = -Infinity;
        let lowCycle = 0;
        let highCycle = 0;
        let continuous = true;
        let previousCycle = start;
        let previousRetired = -1;
        const last = end - 1;
        for (let cycle = start; cycle <= last; cycle = Math.min(cycle + stride, last)) {
            const retired = source.retiredAt(cycle);
            const before = source.retiredAt(cycle - size);
            if (retired <= before) {
                continuous = false;
            } else {
                // Connect sparse samples only when they share at least one retired instruction.
                if (cycle - previousCycle > 1 && previousRetired <= before) continuous = false;
                const value = size / (retired - before);
                if (value < low) {
                    low = value;
                    lowCycle = cycle;
                }
                if (value > high) {
                    high = value;
                    highCycle = cycle;
                }
            }
            previousRetired = retired;
            previousCycle = cycle;
            if (cycle === last) break;
        }
        return {low, high, lowCycle, highCycle, continuous};
    }

    function mergeBuckets(left, right) {
        if (!right) return left;
        const low = left.low <= right.low ? left : right;
        const high = left.high >= right.high ? left : right;
        return {
            low: low.low, high: high.high, lowCycle: low.lowCycle, highCycle: high.highCycle,
            continuous: left.continuous && right.continuous
        };
    }

    function powerOfTwoAtLeast(value) {
        return 2 ** Math.max(0, Math.ceil(Math.log2(value)));
    }

    async function buildBuckets(source, size, current) {
        const leaf = [];
        const end = source.cycleCount + 1;
        const count = Math.max(0, source.cycleCount - size);
        const width = powerOfTwoAtLeast(Math.max(32, count / maxOverviewBuckets));
        const stride = powerOfTwoAtLeast(count / maxOverviewSamples);
        let deadline = performance.now() + 10;
        for (let start = size + 1; start < end; start += width) {
            leaf.push(scanBucket(source, size, start, Math.min(end, start + width), stride));
            if ((leaf.length & 63) === 0 && performance.now() >= deadline) {
                await new Promise(resolve => setTimeout(resolve, 0));
                if (!current()) return null;
                deadline = performance.now() + 10;
            }
        }
        const levels = [leaf];
        let level = leaf;
        while (level.length > 1) {
            const parent = [];
            for (let i = 0; i < level.length; i += 2) parent.push(mergeBuckets(level[i], level[i + 1]));
            levels.push(parent);
            level = parent;
        }
        return {levels, width, stride};
    }

    function readBucket(level, index, start, end) {
        const span = bucketWidth * 2 ** level;
        const first = windowSize + 1 + index * span;
        if (start === first && end === Math.min(trace.cycleCount + 1, first + span)) {
            return buckets[level][index];
        }
        const mid = first + span / 2;
        if (level === 0) return scanBucket(trace, windowSize, start, end, sampleStride);
        if (end <= mid) return readBucket(level - 1, index * 2, start, end);
        if (start >= mid) return readBucket(level - 1, index * 2 + 1, start, end);
        return mergeBuckets(readBucket(level - 1, index * 2, start, mid),
            readBucket(level - 1, index * 2 + 1, mid, end));
    }

    function chartPoints(budget) {
        const points = [];
        const end = viewStart + viewCount;
        if (viewCount <= budget) {
            for (let cycle = viewStart; cycle < end; cycle += 1) {
                const value = valueAt(cycle);
                points.push(Number.isFinite(value) ? {cycle, value} : null);
            }
            return points;
        }

        const span = powerOfTwoAtLeast(viewCount * 4 / budget);
        const level = Math.log2(span / bucketWidth);
        const stride = powerOfTwoAtLeast(viewCount / 8192);
        const first = windowSize + 1;
        const firstBucket = Math.floor((viewStart - first) / span);
        for (let index = firstBucket; first + index * span < end; index += 1) {
            const start = Math.max(viewStart, first + index * span);
            const stop = Math.min(end, first + (index + 1) * span);
            const bucket = level >= 0 && stride >= sampleStride ? readBucket(level, index, start, stop) :
                scanBucket(trace, windowSize, start, stop, stride);
            if (!bucket.lowCycle) {
                points.push(null);
            } else if (!bucket.continuous) {
                // Only connect points from buckets whose full span has a CPI.
                points.push(null, {cycle: bucket.lowCycle, value: bucket.low}, null);
                if (bucket.highCycle !== bucket.lowCycle) {
                    points.push({cycle: bucket.highCycle, value: bucket.high}, null);
                }
            } else {
                const cycles = new Set([start, bucket.lowCycle, bucket.highCycle, stop - 1]);
                for (const cycle of [...cycles].sort((a, b) => a - b)) {
                    const value = cycle === bucket.lowCycle ? bucket.low :
                        cycle === bucket.highCycle ? bucket.high : valueAt(cycle);
                    points.push({cycle, value});
                }
            }
        }
        return points;
    }

    function draw() {
        if (hover) hover.hidden = true;
        const width = canvas.clientWidth;
        const height = canvas.clientHeight;
        if (!context || !trace || width < 80 || height < 50) return;

        const ratio = window.devicePixelRatio || 1;
        canvas.width = Math.round(width * ratio);
        canvas.height = Math.round(height * ratio);
        context.setTransform(ratio, 0, 0, ratio, 0, 0);
        context.font = '11px system-ui, sans-serif';
        const style = getComputedStyle(canvas);
        const muted = style.getPropertyValue('--muted');

        const budget = Math.max(128, Math.min(width, 1600));
        const preview = viewCount > budget;
        canvas.title = preview ? '概览使用分段采样，放大可查看逐拍 CPI。' + plotTitle : plotTitle;
        canvas.setAttribute('aria-label', preview ? '按特权级着色的 CPI 采样概览，放大可查看逐拍 CPI' :
            '按特权级着色的逐拍窗口 CPI 折线图');
        if (!viewCount) {
            plot = null;
            context.fillStyle = muted;
            context.textAlign = 'center';
            context.textBaseline = 'middle';
            context.fillText('轨迹尚无完整窗口', width / 2, height / 2);
            moveCursor();
            return;
        }

        const points = chartPoints(budget);
        const ticks = verticalTicks(points);
        const labels = ticks.map(value => tickLabel.format(value));
        const labelWidth = Math.max(0, ...labels.map(label => context.measureText(label).width));
        plot = {
            left: Math.max(32, Math.ceil(labelWidth) + 16), right: width - 12,
            top: 12, bottom: height - 24, min: ticks[0] ?? 0, max: ticks.at(-1) ?? 1
        };
        context.fillStyle = muted;
        context.strokeStyle = style.getPropertyValue('--border');
        context.textBaseline = 'middle';
        context.textAlign = 'right';
        context.beginPath();
        for (const [index, value] of ticks.entries()) {
            const y = yAt(value);
            context.moveTo(plot.left, y);
            context.lineTo(plot.right, y);
            context.fillText(labels[index], plot.left - 8, y);
        }
        context.stroke();

        const labelY = plot.bottom + 5;
        context.textBaseline = 'top';
        const lastCycle = viewStart + viewCount - 1;
        if (viewCount > 1) {
            const divisions = Math.max(1, Math.floor((plot.right - plot.left) / 96));
            const cycleStep = tickStep(Math.max(1, (viewCount - 1) / divisions));
            context.textAlign = 'left';
            context.fillText(tickLabel.format(viewStart), plot.left, labelY);
            context.textAlign = 'center';
            const firstTick = Math.ceil(viewStart / cycleStep) * cycleStep;
            for (let cycle = firstTick; cycle < lastCycle; cycle += cycleStep) {
                const x = xAt(cycle);
                if (x >= plot.left + 68 && x <= plot.right - 68) {
                    context.fillText(tickLabel.format(cycle), x, labelY);
                }
            }
        }
        context.textAlign = viewCount === 1 ? 'center' : 'right';
        context.fillText(tickLabel.format(lastCycle) + ' 拍', xAt(lastCycle), labelY);

        if (ticks.length) {
            context.strokeStyle = context.fillStyle = seriesColor(style, budget);
            drawSeries(points);
        } else {
            context.textAlign = 'center';
            context.textBaseline = 'middle';
            const retired = trace.retiredAt(lastCycle) - trace.retiredAt(viewStart - windowSize);
            const label = retired > 0 ? '概览未采样到退休周期，放大可查看' : '区间内无指令退休';
            context.fillText(label, (plot.left + plot.right) / 2, (plot.top + plot.bottom) / 2);
        }

        cursor.style.top = plot.top + 'px';
        cursor.style.height = (plot.bottom - plot.top) + 'px';
        moveCursor();
    }

    function clamp(value, low, high) {
        return Math.max(low, Math.min(value, high));
    }

    function minViewCount() {
        return Math.min(2, availableCycles);
    }

    function sliders(start = viewStart, count = viewCount) {
        const first = windowSize + 1;
        const last = first + availableCycles - 1;
        const end = start + count - 1;
        const min = minViewCount();
        return [
            {control: startHandle, value: start, min: first, max: end - min + 1},
            {control: panHandle, value: start, min: first, max: last - count + 1},
            {control: endHandle, value: end, min: start + min - 1, max: last}
        ];
    }

    function updateNavigator() {
        const enabled = availableCycles > minViewCount();
        const span = availableCycles ? viewCount / availableCycles : 1;
        const offset = availableCycles ? (viewStart - windowSize - 1) / availableCycles : 0;
        viewport.style.setProperty('--cpi-start', offset);
        viewport.style.setProperty('--cpi-span', span);
        navigator.toggleAttribute('data-disabled', !enabled);
        for (const {control, min, max, value} of sliders()) {
            control.disabled = !enabled;
            control.setAttribute('aria-valuemin', enabled ? min : 0);
            control.setAttribute('aria-valuemax', enabled ? max : 0);
            control.setAttribute('aria-valuenow', enabled ? value : 0);
            control.setAttribute('aria-valuetext', !viewCount ? '无完整窗口' :
                control === panHandle ? viewStart + ' 至 ' + (viewStart + viewCount - 1) + ' 拍' :
                value + ' 拍');
        }
    }

    function setView(start, count, refresh = false) {
        const first = windowSize + 1;
        const visible = clamp(count, minViewCount(), availableCycles);
        const begin = clamp(Math.round(start), first, first + availableCycles - visible);
        if (!refresh && begin === viewStart && visible === viewCount) return;
        viewStart = begin;
        viewCount = visible;
        updateNavigator();
        canvas.toggleAttribute('data-zoomed', viewCount < availableCycles);
        draw();
    }

    function moveSlider(slider, value, start, count) {
        const next = clamp(Math.round(value), slider.min, slider.max);
        if (slider.control === startHandle) setView(next, start + count - next);
        else if (slider.control === endHandle) setView(start, next - start + 1);
        else setView(next, count);
    }

    function followPlayhead() {
        if (!follow.checked || !viewCount || viewCount === availableCycles || panDrag || rangeDrag) return;
        const target = Math.max(activeCycle, windowSize + 1);
        if (!inView(target)) setView(target - Math.floor(viewCount / 2), viewCount);
    }

    function plotFraction(event) {
        if (!plot) return null;
        const {left, top} = canvas.getBoundingClientRect();
        const x = event.clientX - left;
        const y = event.clientY - top;
        if (x < plot.left || x > plot.right || y < plot.top || y > plot.bottom) return null;
        return (x - plot.left) / (plot.right - plot.left);
    }

    async function rebuild(source, size, {resetViewport = false, signal} = {}) {
        if (signal?.aborted) return false;
        const task = {};
        building = task;
        const current = () => building === task && !signal?.aborted;
        const summary = await buildBuckets(source, size, current);
        if (!summary || !current()) return false;
        building = undefined;
        stopRangeDrag();

        const full = resetViewport || viewCount === availableCycles;
        trace = source;
        windowSize = size;
        availableCycles = Math.max(0, source.cycleCount - size);
        buckets = summary.levels;
        bucketWidth = summary.width;
        sampleStride = summary.stride;
        setView(full ? windowSize + 1 : viewStart, full ? availableCycles : viewCount, true);
        followPlayhead();
        showCycle(activeCycle);
        return true;
    }

    function automaticWindow(count) {
        const target = Math.max(32, Math.round(count / 1000));
        const step = 10 ** Math.floor(Math.log10(target));
        return Math.min(Math.max(1, Math.floor(count / 4)),
            target <= 32 ? 32 : Math.ceil(target / step) * step);
    }

    function chooseWindow(size, automatic) {
        requestedWindow = size;
        input.value = size;
        if (auto) auto.disabled = automatic;
    }

    function stopRangeDrag() {
        if (rangeDrag && navigator.hasPointerCapture(rangeDrag.id)) navigator.releasePointerCapture(rangeDrag.id);
        rangeDrag = undefined;
        navigator.removeAttribute('data-dragging');
    }

    function clear() {
        building = undefined;
        trace = undefined;
        buckets = [];
        availableCycles = 0;
        viewStart = 1;
        viewCount = 0;
        plot = undefined;
        activeValue = NaN;
        panDrag = undefined;
        stopRangeDrag();
        input.disabled = true;
        updateNavigator();
        if (auto) auto.disabled = true;
        output.textContent = '—';
        delete output.dataset.privilege;
        delete point.dataset.privilege;
        sample.textContent = sample.title = '';
        canvas.removeAttribute('data-dragging');
        canvas.removeAttribute('data-zoomed');
        if (hover) hover.hidden = true;
        context?.clearRect(0, 0, canvas.width, canvas.height);
        moveCursor();
    }

    input.addEventListener('change', () => {
        const size = input.valueAsNumber;
        if (trace && Number.isSafeInteger(size) && size >= 1 && size !== requestedWindow) {
            chooseWindow(size, false);
            void rebuild(trace, size);
        }
        input.value = requestedWindow;
    });
    auto?.addEventListener('click', () => {
        const size = automaticWindow(trace.cycleCount);
        chooseWindow(size, true);
        void rebuild(trace, size);
    });
    follow.addEventListener('change', followPlayhead);
    navigator.addEventListener('pointerdown', event => {
        if (!event.isPrimary || event.button !== 0 || availableCycles <= minViewCount()) return;
        const {left, width} = navigator.getBoundingClientRect();
        // Leave room for both grips even when the visible range is only a few cycles.
        const gripWidth = parseFloat(getComputedStyle(navigator).getPropertyValue('--cpi-thumb-min')) || 38;
        const cyclesPerPixel = availableCycles / Math.max(1, width - gripWidth);
        const control = event.target.closest('button');
        if (!control && !event.target.closest('#cpi-viewport')) {
            const center = windowSize + 1 + (event.clientX - left - gripWidth / 2) * cyclesPerPixel;
            setView(center - viewCount / 2, viewCount);
        }
        const slider = sliders().find(item => item.control === (control ?? panHandle));
        const scale = event.shiftKey ? Math.min(cyclesPerPixel, Math.max(0.25, viewCount / 100)) : cyclesPerPixel;
        rangeDrag = {id: event.pointerId, x: event.clientX, start: viewStart, count: viewCount, scale, slider};
        navigator.setPointerCapture(event.pointerId);
        navigator.setAttribute('data-dragging', slider.control === panHandle ? 'pan' : 'edge');
    });
    navigator.addEventListener('pointermove', event => {
        if (rangeDrag?.id !== event.pointerId) return;
        const {x, start, count, scale, slider} = rangeDrag;
        moveSlider(slider, slider.value + (event.clientX - x) * scale, start, count);
    });
    navigator.addEventListener('lostpointercapture', stopRangeDrag);
    navigator.addEventListener('dblclick', () => {
        if (viewCount < availableCycles) setView(windowSize + 1, availableCycles);
    });
    navigator.addEventListener('keydown', event => {
        if (event.altKey || event.ctrlKey || event.metaKey) return;
        const slider = sliders().find(({control}) => control === event.target);
        if (!slider || slider.control.disabled) return;
        const step = event.shiftKey ? Math.max(1, Math.round(viewCount / 10)) : 1;
        const target = {
            ArrowLeft: slider.value - step, ArrowRight: slider.value + step,
            ArrowDown: slider.value - step, ArrowUp: slider.value + step,
            Home: slider.min, End: slider.max
        }[event.key];
        if (target === undefined) return;
        event.preventDefault();
        event.stopPropagation();
        moveSlider(slider, target, viewStart, viewCount);
    });
    canvas.addEventListener('pointerdown', event => {
        if (!event.isPrimary || event.button !== 0 || plotFraction(event) === null) return;
        if (hover) hover.hidden = true;
        canvas.setPointerCapture(event.pointerId);
        panDrag = {
            x: event.clientX, y: event.clientY, id: event.pointerId, start: viewStart,
            cyclesPerPixel: (viewCount - 1) / (plot.right - plot.left), moved: false
        };
    });
    canvas.addEventListener('pointermove', event => {
        if (panDrag?.id !== event.pointerId) {
            if (!hover) return;
            const fraction = plotFraction(event);
            hover.hidden = fraction === null;
            if (hover.hidden) return;
            const cycle = viewStart + Math.round(fraction * (viewCount - 1));
            const value = valueAt(cycle);
            const mode = privilege[trace.privilegeAt(cycle)];
            hover.textContent = cycle + ' 拍 · CPI ' + (Number.isFinite(value) ? value.toFixed(2) : '—') +
                ' · ' + (mode ? mode + ' 模式' : '特权级未知');
            hover.style.left = clamp(xAt(cycle), plot.left + hover.offsetWidth / 2, plot.right - hover.offsetWidth / 2) + 'px';
            return;
        }
        const distance = event.clientX - panDrag.x;
        if (Math.hypot(distance, event.clientY - panDrag.y) > 4) panDrag.moved = true;
        if (panDrag.moved && viewCount < availableCycles) {
            canvas.setAttribute('data-dragging', '');
            setView(panDrag.start - distance * panDrag.cyclesPerPixel, viewCount);
        }
    });
    canvas.addEventListener('pointerup', event => {
        if (panDrag?.id !== event.pointerId || panDrag.moved) return;
        const fraction = plotFraction(event);
        if (fraction !== null) onSeek(viewStart + Math.round(fraction * (viewCount - 1)));
    });
    canvas.addEventListener('lostpointercapture', () => {
        panDrag = null;
        canvas.removeAttribute('data-dragging');
    });
    canvas.addEventListener('pointerleave', () => {
        if (hover) hover.hidden = true;
    });

    new ResizeObserver(draw).observe(canvas);

    return {
        async load(source, {signal, cycle = 1} = {}) {
            if (signal?.aborted) return false;
            clear();
            activeCycle = cycle;
            const size = automaticWindow(source.cycleCount);
            chooseWindow(size, true);
            const ready = await rebuild(source, size, {resetViewport: true, signal});
            if (ready) input.disabled = false;
            return ready;
        },
        clear,
        showCycle
    };
}
