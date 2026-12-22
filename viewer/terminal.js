'use strict';

function createTerminalReplay(events) {
    let next, lines, x, y, escape, input, rx, tx;
    const buffer = new Uint8Array(1);

    function reset() {
        next = x = y = 0;
        lines = [[]];
        escape = input = '';
        rx = new TextDecoder();
        tx = new TextDecoder();
    }

    function print(char) {
        if (char === '\x1b') {
            escape = char;
        } else if (escape) {
            escape += char;
            if (/^\x1b\[[0-9;]*$/.test(escape) && escape.length < 32) return;
            if (escape === '\x1b[2J') {
                lines = [[]];
                x = y = 0;
            } else if (/^\x1b\[(1;1)?H$/.test(escape)) {
                x = y = 0;
            } else if (escape === '\x1b[K') {
                lines[y].splice(x);
            }
            escape = '';
        } else if (char === '\n') {
            x = 0;
            if (++y === 200) {
                lines.shift();
                y--;
            }
            lines[y] ??= [];
        } else if (char === '\r') x = 0;
        else if (char === '\b') x = Math.max(0, x - 1);
        else if (char === '\t') x += 8 - x % 8;
        else if (char >= ' ' && char !== '\x7f') {
            while (lines[y].length < x) lines[y].push(' ');
            lines[y][x++] = char;
        }
    }

    function seek(cycle) {
        if (next === undefined || (next && events[next - 1].cycle > cycle)) reset();
        else if (next === events.length || events[next].cycle > cycle) return null;
        while (next < events.length && events[next].cycle <= cycle) {
            const event = events[next++];
            buffer[0] = event.byte;
            if (event.input) {
                const char = rx.decode(buffer, {stream: true});
                const key = {'\r': '↵', '\n': '↵', '\b': '⌫', '\x7f': '⌫', '\t': '⇥', '\x1b': '⎋'}[char];
                input = (input + (key ?? char)).slice(-160);
            } else {
                for (const char of tx.decode(buffer, {stream: true})) print(char);
            }
        }
        const rows = lines.map(line => line.join(''));
        // Convert the code point column to a UTF-16 offset for DOM text slicing.
        let cursor = lines[y].slice(0, x).join('').length;
        for (let i = 0; i < y; i++) cursor += rows[i].length + 1;
        const padding = Math.max(0, x - lines[y].length);
        rows[y] += ' '.repeat(padding);
        return {output: rows.join('\n'), input, cursor: cursor + padding};
    }

    return {seek};
}
