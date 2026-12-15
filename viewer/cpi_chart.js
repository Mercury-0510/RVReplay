'use strict';

function createCpiChart(section, onSeek, privilege) {
    const input = section.querySelector('#cpi-window');
    const auto = section.querySelector('#cpi-auto');
    const dividerButton = section.querySelector('#cpi-dividers');
    const canvas = section.querySelector('#cpi-plot');
    const output = section.querySelector('#cpi-value');
    const sample = section.querySelector('#cpi-sample');
    const cursor = section.querySelector('#cpi-cursor');
    const point = section.querySelector('#cpi-point');
    const hover = section.querySelector('#cpi-hover');
    const navigator = section.querySelector('#cpi-navigator');
    const privilegeSwitches = section.querySelector('#cpi-privilege-switches');
    const viewport = section.querySelector('#cpi-viewport');
    const startHandle = section.querySelector('#cpi-range-start');
    const panHandle = section.querySelector('#cpi-range-pan');
    const endHandle = section.querySelector('#cpi-range-end');
    const overviewCursor = section.querySelector('#cpi-overview-cursor');
    const follow = section.querySelector('#cpi-follow');
    const context = canvas.getContext('2d');
    const switchContext = privilegeSwitches.getContext('2d');
    const canFadeFill = CSS.supports('color', 'color-mix(in srgb, black 32%, transparent)');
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
    let wheelZoom;
    let showDividers = dividerButton?.getAttribute('aria-pressed') !== 'false';
    let privilegeChangeCache;
    let privilegeChangeCacheTrace;

    function lowerBound(items, target) {
        let lo = 0;
        let hi = items.length;
        while (lo < hi) {
            const mid = (lo + hi) >>> 1;
            if (items[mid] < target) lo = mid + 1;
            else hi = mid;
        }
        return lo;
    }

    function cachedPrivilegeChanges() {
        if (privilegeChangeCache && privilegeChangeCacheTrace === trace)
            return privilegeChangeCache;
        const cycles = [];
        const modes = [];
        trace?.forEachPrivilegeChange((cycle, mode) => {
            cycles.push(cycle);
            modes.push(mode);
        });
        privilegeChangeCache = {cycles, modes};
        privilegeChangeCacheTrace = trace;
        return privilegeChangeCache;
    }

    function privilegeDividerXs() {
        if (!trace || !plot || !viewCount) return [];
        const {cycles} = cachedPrivilegeChanges();
        if (!cycles.length) return [];
        const {left, right} = plot;
        const width = right - left;
        if (width <= 0) return [];
        const first = lowerBound(cycles, viewStart);
        const last = lowerBound(cycles, viewStart + viewCount);
        const columns = new Set();
        const maxColumn = Math.max(0, Math.floor(width) - 1);
        const span = Math.max(1, viewCount - 1);
        for (let index = first; index < last; index += 1) {
            const fraction = viewCount <= 1 ? 0 : (cycles[index] - viewStart) / span;
            const column = Math.min(maxColumn, Math.max(0, Math.floor(fraction * width)));
            columns.add(column);
        }
        return [...columns].sort((a, b) => a - b)
            .map(column => Math.min(right, left + column + 0.5));
    }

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
        overviewCursor.hidden = !trace;
        if (!overviewCursor.hidden) {
            navigator.style.setProperty('--cpi-position', (activeCycle - 1) / Math.max(1, trace.cycleCount - 1));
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

    function drawSeries(points, bands) {
        const line = new Path2D();
        const area = new Path2D();
        const dots = new Path2D();
        let run;
        let startX;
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
                run = new Path2D();
                run.moveTo(x, y);
                startX = x;
            } else if (previous.value === value) {
                run.lineTo(x, y);
            } else {
                const third = (x - xAt(previous.cycle)) / 3;
                run.bezierCurveTo(x - 2 * third, yAt(previous.value + previousSlope * span / 3),
                    x - third, yAt(value - slope * span / 3), x, y);
            }
            if (!next) {
                line.addPath(run);
                run.lineTo(x, plot.bottom);
                run.lineTo(startX, plot.bottom);
                run.closePath();
                area.addPath(run);
            }
            previousSlope = slope;
        }
        const color = drawSeriesFill(area, bands, showDividers ? privilegeDividerXs() : []);
        context.strokeStyle = context.fillStyle = color;
        context.lineWidth = 1.75;
        context.lineJoin = 'round';
        context.lineCap = 'round';
        context.stroke(line);
        context.fill(dots);
    }

    function seriesBands(style, budget) {
        const fallback = style.getPropertyValue('--muted').trim();
        const colors = Object.fromEntries(Object.entries(privilege).map(([code, name]) =>
            [code, style.getPropertyValue('--privilege-' + name.toLowerCase()).trim()]));
        const intervals = Math.min(viewCount, budget) - 1;
        const bands = [{offset: 0, color: colors[trace.privilegeAt(viewStart)] || fallback}];
        // Resolve at most one privilege sample per plotted pixel on an overview.
        for (let i = 1; i <= intervals; i += 1) {
            const cycle = viewStart + Math.round(i * (viewCount - 1) / intervals);
            const color = colors[trace.privilegeAt(cycle)] || fallback;
            if (color !== bands.at(-1).color) bands.push({offset: (i - 0.5) / intervals, color});
        }
        return bands;
    }

    function drawSeriesFill(area, bands, switches) {
        const {left, right, top, bottom} = plot;
        const width = right - left;
        const height = bottom - top;
        const stroke = bands.length > 1 ? context.createLinearGradient(left, 0, right, 0) : null;
        const masks = new Map();
        const dividers = new Path2D();
        const stripDividers = new Path2D();
        for (const boundary of switches) {
            dividers.moveTo(boundary, top);
            dividers.lineTo(boundary, bottom);
            stripDividers.moveTo(boundary, bottom + 1);
            stripDividers.lineTo(boundary, bottom + 4);
        }
        for (const [index, {offset, color}] of bands.entries()) {
            const end = bands[index + 1]?.offset ?? 1;
            const x = left + offset * width;
            const bandWidth = (end - offset) * width;
            stroke?.addColorStop(offset, color);
            stroke?.addColorStop(end, color);
            if (!masks.has(color)) masks.set(color, new Path2D());
            masks.get(color).rect(x, top, bandWidth, height);
        }

        context.save();
        context.clip(area);
        for (const [color, mask] of masks) {
            if (canFadeFill) {
                const fade = context.createLinearGradient(0, top, 0, bottom);
                fade.addColorStop(0, `color-mix(in srgb, ${color} 32%, transparent)`);
                fade.addColorStop(1, `color-mix(in srgb, ${color} 13%, transparent)`);
                context.fillStyle = fade;
            } else {
                context.globalAlpha = 0.22;
                context.fillStyle = color;
            }
            context.fill(mask);
        }
        context.globalAlpha = 1;
        context.strokeStyle = '#000';
        context.lineWidth = 1;
        context.stroke(dividers);
        context.restore();

        // A thin band below the baseline keeps privilege visible when the curve hugs the axis.
        const color = stroke ?? bands[0].color;
        context.save();
        context.globalAlpha = 0.46;
        context.fillStyle = color;
        context.fillRect(left, bottom + 1, width, 3);
        context.globalAlpha = 1;
        context.strokeStyle = '#000';
        context.lineWidth = 1;
        context.stroke(stripDividers);
        context.restore();
        return color;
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

    function draw(anchor) {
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

        let points = chartPoints(budget);
        let ticks = verticalTicks(points);
        let labels = ticks.map(value => tickLabel.format(value));
        const labelWidth = Math.max(0, ...labels.map(label => context.measureText(label).width));
        const right = width - 12;
        const left = Math.min(right - 8, Math.max(32, Math.ceil(labelWidth) + 16));
        if (anchor) {
            // Tick labels can resize the plot when zooming into a different CPI range.
            const fraction = clamp((anchor.x - left) / (right - left), 0, 1);
            const start = clampViewStart(anchor.cycle - fraction * (viewCount - 1), viewCount);
            if (start !== viewStart) {
                viewStart = start;
                points = chartPoints(budget);
                ticks = verticalTicks(points);
                labels = ticks.map(value => tickLabel.format(value));
            }
        }
        plot = {
            left, right,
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
            context.fillText(labels[index], plot.left - 8, y, plot.left - 12);
        }
        context.stroke();

        const labelY = plot.bottom + 7;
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
            drawSeries(points, seriesBands(style, budget));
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
        const scale = Math.max(1, (trace?.cycleCount ?? 0) - 1);
        const span = viewCount ? (viewCount - 1) / scale : 0;
        const center = viewCount ? (viewStart - 1) / scale + span / 2 : 0.5;
        viewport.style.setProperty('--cpi-center', center);
        viewport.style.setProperty('--cpi-span', span);
        viewport.hidden = !viewCount;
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

    function drawPrivilegeSwitches() {
        if (!switchContext || !trace || !privilegeSwitches.clientWidth) return;
        const ratio = window.devicePixelRatio || 1;
        const width = Math.round(privilegeSwitches.clientWidth * ratio);
        const height = Math.round(privilegeSwitches.clientHeight * ratio);
        privilegeSwitches.width = width;
        privilegeSwitches.height = height;
        const pixels = new Uint8Array(width);
        const last = Math.max(1, trace.cycleCount - 1);
        const {cycles, modes} = cachedPrivilegeChanges();
        // Each device pixel keeps all destination modes that map to it.
        for (let index = 0; index < cycles.length; index += 1) {
            pixels[Math.round((cycles[index] - 1) * (width - 1) / last)] |= 1 << modes[index];
        }
        const style = getComputedStyle(privilegeSwitches);
        const lanes = Object.entries(privilege);
        const barWidth = Math.max(1, Math.round(ratio));
        const laneHeight = height / lanes.length;
        switchContext.globalAlpha = 0.82;
        for (const [index, [mode, name]] of lanes.entries()) {
            const top = Math.round(index * laneHeight);
            const barHeight = Math.max(1, Math.round((index + 1) * laneHeight) - top - barWidth);
            const mask = 1 << mode;
            switchContext.fillStyle = style.getPropertyValue('--privilege-' + name.toLowerCase());
            for (let x = 0; x < width; x += 1) {
                if (pixels[x] & mask) switchContext.fillRect(x, top, barWidth, barHeight);
            }
        }
    }

    function clampViewStart(start, count) {
        const first = windowSize + 1;
        return clamp(Math.round(start), first, first + availableCycles - count);
    }

    function setView(start, count, refresh = false, anchor) {
        cancelWheelZoom();
        const visible = clamp(count, minViewCount(), availableCycles);
        const begin = clampViewStart(start, visible);
        if (!refresh && begin === viewStart && visible === viewCount) return;
        viewStart = begin;
        viewCount = visible;
        draw(anchor);
        updateNavigator();
        canvas.toggleAttribute('data-zoomed', viewCount < availableCycles);
    }

    function zoomAt(factor, fraction, cycle = viewStart + fraction * (viewCount - 1)) {
        if (factor === 1) return;
        const scaled = Math.round(viewCount * factor);
        const requested = factor < 1 ? Math.min(viewCount - 1, scaled) : Math.max(viewCount + 1, scaled);
        const count = clamp(requested, minViewCount(), availableCycles);
        if (count !== viewCount) {
            const x = plot.left + fraction * (plot.right - plot.left);
            setView(cycle - fraction * (count - 1), count, false, {x, cycle});
        }
    }

    function zoomFromPlayhead(direction) {
        if (viewCount < 2 || !plot || !canvas.clientWidth || panDrag || rangeDrag) return false;
        cancelWheelZoom();
        const anchor = clamp(activeCycle, windowSize + 1, windowSize + availableCycles);
        const fraction = inView(anchor) ? (anchor - viewStart) / (viewCount - 1) : 0.5;
        zoomAt(1.25 ** -direction, fraction, anchor);
        return true;
    }

    function cancelWheelZoom() {
        if (wheelZoom) cancelAnimationFrame(wheelZoom.frame);
        wheelZoom = undefined;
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
        const sourceChanged = source !== trace;
        trace = source;
        windowSize = size;
        availableCycles = Math.max(0, source.cycleCount - size);
        buckets = summary.levels;
        bucketWidth = summary.width;
        sampleStride = summary.stride;
        setView(full ? windowSize + 1 : viewStart, full ? availableCycles : viewCount, true);
        if (sourceChanged) drawPrivilegeSwitches();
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
        cancelWheelZoom();
        building = undefined;
        trace = undefined;
        privilegeChangeCache = undefined;
        privilegeChangeCacheTrace = undefined;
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
        switchContext?.clearRect(0, 0, privilegeSwitches.width, privilegeSwitches.height);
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
    dividerButton?.addEventListener('click', () => {
        showDividers = !showDividers;
        dividerButton.setAttribute('aria-pressed', String(showDividers));
        if (trace) draw();
    });
    follow.addEventListener('change', followPlayhead);
    navigator.addEventListener('pointerdown', event => {
        if (!event.isPrimary || event.button !== 0 || availableCycles <= minViewCount()) return;
        const {left} = navigator.getBoundingClientRect();
        const cyclesPerPixel = (trace.cycleCount - 1) / Math.max(1, navigator.clientWidth);
        const control = event.target.closest('button');
        if (!control && !event.target.closest('#cpi-viewport')) {
            const center = 1 + (event.clientX - left - navigator.clientLeft) * cyclesPerPixel;
            setView(center - (viewCount - 1) / 2, viewCount);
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
    canvas.addEventListener('wheel', event => {
        if (viewCount < 2 || panDrag || rangeDrag || event.ctrlKey || event.metaKey || event.altKey) return;
        const fraction = plotFraction(event);
        const mode = event.deltaMode;
        const delta = event.deltaY || (event.shiftKey ? event.deltaX : 0);
        if (fraction === null || !delta) return;
        event.preventDefault();
        const unit = mode === WheelEvent.DOM_DELTA_LINE ? 16 :
            mode === WheelEvent.DOM_DELTA_PAGE ? canvas.clientHeight : 1;
        const step = clamp(delta * unit, -240, 240) / (event.shiftKey ? 1200 : 420);
        // Trackpads can deliver multiple wheel events within one frame.
        if (!wheelZoom) {
            wheelZoom = {step: 0, fraction, frame: requestAnimationFrame(() => {
                const pending = wheelZoom;
                wheelZoom = undefined;
                zoomAt(2 ** pending.step, pending.fraction);
            })};
        }
        wheelZoom.step += step;
        wheelZoom.fraction = fraction;
    }, {passive: false});
    canvas.addEventListener('pointerdown', event => {
        if (!event.isPrimary || event.button !== 0 || plotFraction(event) === null) return;
        cancelWheelZoom();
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

    new ResizeObserver(() => draw()).observe(canvas);
    new ResizeObserver(drawPrivilegeSwitches).observe(privilegeSwitches);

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
        showCycle,
        zoomFromPlayhead
    };
}
