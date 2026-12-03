'use strict';

function createCpiChart(section, onSeek) {
    const input = section.querySelector('#cpi-window');
    const auto = section.querySelector('#cpi-auto');
    const canvas = section.querySelector('#cpi-plot');
    const output = section.querySelector('#cpi-value');
    const sample = section.querySelector('#cpi-sample');
    const cursor = section.querySelector('#cpi-cursor');
    const point = section.querySelector('#cpi-point');
    const pan = section.querySelector('#cpi-pan');
    const follow = section.querySelector('#cpi-follow');
    const zoomIn = section.querySelector('#cpi-zoom-in');
    const zoomOut = section.querySelector('#cpi-zoom-out');
    const reset = section.querySelector('#cpi-reset');
    const resize = section.querySelector('#cpi-resize');
    const context = canvas.getContext('2d');
    const plotTitle = canvas.title;
    const tickLabel = new Intl.NumberFormat('zh-CN', {maximumFractionDigits: 8});
    const bucketWidth = 32;
    let trace;
    let availableCycles = 0;
    let buckets = [];
    let windowSize = input.valueAsNumber;
    let activeCycle = 1;
    let activeValue = NaN;
    let viewStart = 1;
    let viewCount = 0;
    let plot;
    let panDrag;
    let heightDrag;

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
        const visible = plot && (beforeWindow || inView(activeCycle));
        cursor.hidden = !visible;
        point.hidden = !visible || !Number.isFinite(activeValue);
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
        const retired = cycle > windowSize ? retiredInWindow(cycle) : 0;
        activeValue = retired > 0 ? windowSize / retired : NaN;
        output.textContent = Number.isFinite(activeValue) ? activeValue.toFixed(2) : '—';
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

    function scanBucket(start, end) {
        let low = Infinity;
        let high = -Infinity;
        let lowCycle = 0;
        let highCycle = 0;
        let continuous = true;
        for (let cycle = start; cycle < end; cycle += 1) {
            const value = valueAt(cycle);
            if (!Number.isFinite(value)) {
                continuous = false;
                continue;
            }
            if (value < low) {
                low = value;
                lowCycle = cycle;
            }
            if (value > high) {
                high = value;
                highCycle = cycle;
            }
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

    function buildBuckets() {
        const leaf = [];
        const end = trace.cycleCount + 1;
        for (let start = windowSize + 1; start < end; start += bucketWidth) {
            leaf.push(scanBucket(start, Math.min(end, start + bucketWidth)));
        }
        buckets = [leaf];
        let level = leaf;
        while (level.length > 1) {
            const parent = [];
            for (let i = 0; i < level.length; i += 2) parent.push(mergeBuckets(level[i], level[i + 1]));
            buckets.push(parent);
            level = parent;
        }
    }

    function readBucket(level, index, start, end) {
        if (level < 0) return scanBucket(start, end);
        const span = bucketWidth * 2 ** level;
        const first = windowSize + 1 + index * span;
        if (start === first && end === Math.min(trace.cycleCount + 1, first + span)) {
            return buckets[level][index];
        }
        const mid = first + span / 2;
        if (level === 0) return scanBucket(start, end);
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

        const span = 2 ** Math.ceil(Math.log2(viewCount * 4 / budget));
        const level = Math.log2(span / bucketWidth);
        const first = windowSize + 1;
        const firstBucket = Math.floor((viewStart - first) / span);
        for (let index = firstBucket; first + index * span < end; index += 1) {
            const start = Math.max(viewStart, first + index * span);
            const stop = Math.min(end, first + (index + 1) * span);
            const bucket = readBucket(level, index, start, stop);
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
        canvas.title = preview ? '概览保留分段峰谷，放大可查看逐拍 CPI。' + plotTitle : plotTitle;
        canvas.setAttribute('aria-label', preview ? 'CPI 采样概览，放大可查看逐拍 CPI' : '按周期显示窗口 CPI 的折线图');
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
            context.strokeStyle = context.fillStyle = style.getPropertyValue('--accent');
            drawSeries(points);
        } else {
            context.textAlign = 'center';
            context.textBaseline = 'middle';
            context.fillText('区间内无指令退休', (plot.left + plot.right) / 2, (plot.top + plot.bottom) / 2);
        }

        cursor.style.top = plot.top + 'px';
        cursor.style.height = (plot.bottom - plot.top) + 'px';
        moveCursor();
    }

    function setView(start, count, refresh = false) {
        const first = trace.cycleCount - availableCycles + 1;
        const minCount = Math.min(2, availableCycles);
        const visible = Math.max(minCount, Math.min(count, availableCycles));
        const lastStart = trace.cycleCount - visible + 1;
        const begin = Math.min(lastStart, Math.max(first, Math.round(start)));
        if (!refresh && begin === viewStart && visible === viewCount) return;
        viewStart = begin;
        viewCount = visible;
        const zoomed = viewCount < availableCycles;
        pan.disabled = zoomOut.disabled = reset.disabled = !zoomed;
        zoomIn.disabled = viewCount <= minCount;
        pan.min = first;
        pan.max = lastStart;
        pan.value = viewStart;
        pan.setAttribute('aria-valuetext', viewCount ? viewStart + ' 至 ' + (viewStart + viewCount - 1) + ' 拍' : '无完整窗口');
        pan.style.setProperty('--cpi-visible', (availableCycles ? 100 * viewCount / availableCycles : 100) + '%');
        canvas.toggleAttribute('data-zoomed', zoomed);
        draw();
    }

    function resetView() {
        setView(windowSize + 1, availableCycles);
    }

    function followPlayhead() {
        if (!follow.checked || !viewCount || viewCount === availableCycles ||
            panDrag?.moved || pan.matches(':active')) return;
        const target = Math.max(activeCycle, windowSize + 1);
        if (!inView(target)) setView(target - Math.floor(viewCount / 2), viewCount);
    }

    function zoom(factor, fraction) {
        const span = Math.min(availableCycles, Math.max(2, Math.round(viewCount * factor)));
        if (span === viewCount) return false;
        const anchor = viewStart + fraction * (viewCount - 1);
        setView(anchor - fraction * (span - 1), span);
        return true;
    }

    function zoomAtCursor(factor) {
        const target = activeCycle <= windowSize ? viewStart : activeCycle;
        const fraction = inView(target) && viewCount > 1 ? (target - viewStart) / (viewCount - 1) : 0.5;
        zoom(factor, fraction);
    }

    function plotFraction(event) {
        if (!plot) return null;
        const {left, top} = canvas.getBoundingClientRect();
        const x = event.clientX - left;
        const y = event.clientY - top;
        if (x < plot.left || x > plot.right || y < plot.top || y > plot.bottom) return null;
        return (x - plot.left) / (plot.right - plot.left);
    }

    function rebuild(resetViewport = false) {
        if (!trace) return;
        const full = resetViewport || viewCount === availableCycles;
        availableCycles = Math.max(0, trace.cycleCount - windowSize);
        buildBuckets();
        setView(full ? windowSize + 1 : viewStart, full ? availableCycles : viewCount, true);
        followPlayhead();
        showCycle(activeCycle);
    }

    function automaticWindow() {
        const target = Math.max(32, Math.round(trace.cycleCount / 1000));
        const step = 10 ** Math.floor(Math.log10(target));
        return Math.min(Math.max(1, Math.floor(trace.cycleCount / 4)),
            target <= 32 ? 32 : Math.ceil(target / step) * step);
    }

    function setAutomaticWindow() {
        windowSize = automaticWindow();
        input.value = windowSize;
        if (auto) auto.disabled = true;
    }

    input.addEventListener('change', () => {
        const size = input.valueAsNumber;
        if (Number.isSafeInteger(size) && size >= 1 && size !== windowSize) {
            windowSize = size;
            if (auto) auto.disabled = false;
            rebuild();
        }
        input.value = windowSize;
    });
    auto?.addEventListener('click', () => {
        setAutomaticWindow();
        rebuild();
    });
    pan.addEventListener('input', () => setView(pan.valueAsNumber, viewCount));
    follow.addEventListener('change', followPlayhead);
    zoomIn.addEventListener('click', () => zoomAtCursor(0.5));
    zoomOut.addEventListener('click', () => zoomAtCursor(2));
    reset.addEventListener('click', resetView);
    canvas.addEventListener('wheel', event => {
        if (event.ctrlKey || event.metaKey || event.deltaY === 0) return;
        const fraction = plotFraction(event);
        if (fraction !== null && zoom(event.deltaY < 0 ? 0.75 : 4 / 3, fraction)) event.preventDefault();
    }, {passive: false});
    canvas.addEventListener('pointerdown', event => {
        if (!event.isPrimary || event.button !== 0 || plotFraction(event) === null) return;
        canvas.setPointerCapture(event.pointerId);
        panDrag = {
            x: event.clientX, y: event.clientY, id: event.pointerId, start: viewStart,
            cyclesPerPixel: (viewCount - 1) / (plot.right - plot.left), moved: false
        };
    });
    canvas.addEventListener('pointermove', event => {
        if (panDrag?.id !== event.pointerId) return;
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

    function setHeight(height) {
        canvas.style.height = Math.max(120, Math.min(600, height)) + 'px';
    }

    resize.addEventListener('pointerdown', event => {
        if (!event.isPrimary || event.button !== 0) return;
        resize.setPointerCapture(event.pointerId);
        heightDrag = {id: event.pointerId, y: event.clientY, height: canvas.clientHeight};
    });
    resize.addEventListener('pointermove', event => {
        if (heightDrag?.id === event.pointerId) {
            setHeight(heightDrag.height + event.clientY - heightDrag.y);
        }
    });
    resize.addEventListener('lostpointercapture', () => { heightDrag = null; });
    resize.addEventListener('keydown', event => {
        if (event.key !== 'ArrowUp' && event.key !== 'ArrowDown') return;
        event.preventDefault();
        setHeight(canvas.clientHeight + (event.key === 'ArrowDown' ? 24 : -24));
    });
    new ResizeObserver(draw).observe(canvas);

    return {
        load(loaded) {
            trace = loaded;
            activeCycle = 1;
            activeValue = NaN;
            setAutomaticWindow();
            rebuild(true);
        },
        showCycle
    };
}
