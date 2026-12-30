// 图示只读取当前页参数。时间轴使用硬件分频后的值，文本结果和复制功能由 C++ 提供。
(() => {
    'use strict';

    let theme = window.chartPalette();
    const number = (n, digits = 5) => String(+n.toPrecision(digits));
    const hex = (n, length) => n.toString(16).toUpperCase().padStart(length, '0');
    const duration = seconds => {
        if (seconds === 0) return '0 s';
        const [factor, unit] = seconds >= 1 ? [1, 's'] : seconds >= 1e-3 ? [1e3, 'ms'] :
            seconds >= 1e-6 ? [1e6, 'µs'] : seconds >= 1e-9 ? [1e9, 'ns'] : [1e12, 'ps'];
        return number(seconds * factor) + ' ' + unit;
    };

    function label(g, message, x, y, color = theme.dim, align = 'left', size = 12, limit = 1000, bold = false) {
        g.font = (bold ? '600 ' : '') + size + 'px system-ui, sans-serif';
        g.textBaseline = 'middle';
        g.textAlign = align;
        g.fillStyle = color;
        g.fillText(message, x, y, limit);
    }

    function pen(g, color, weight) {
        g.strokeStyle = color;
        g.lineWidth = weight;
        g.beginPath();
    }

    function line(g, x1, y1, x2, y2, color = theme.grid, weight = 1) {
        pen(g, color, weight);
        g.moveTo(x1, y1);
        g.lineTo(x2, y2);
        g.stroke();
    }

    function dot(g, x, y, color, r = 3) {
        g.beginPath();
        g.arc(x, y, r, 0, 2 * Math.PI);
        g.fillStyle = color;
        g.fill();
    }

    function ruler(g, left, right, y, value, color = theme.dim) {
        line(g, left, y - 4, left, y + 4, color);
        line(g, right, y - 4, right, y + 4, color);
        line(g, left, y, right, y, color);
        label(g, value, (left + right) / 2, y - 14, color, 'center', 12, right - left + 16);
    }

    function heading(g, w, title, reading) {
        label(g, title, 20, 23, theme.ink, 'left', 14, w * .52, true);
        label(g, reading, w - 20, 23, theme.blue, 'right', 13, w * .42, true);
    }

    function foot(g, w, first, second) {
        line(g, 20, 211, w - 20, 211);
        for (const [i, item] of [first, second].entries()) {
            const x = i ? w / 2 + 8 : 21;
            line(g, x, 230, x, 242, item[1], 3);
            label(g, item[0], x + 10, 236, theme.ink, 'left', 13, w / 2 - 42);
        }
    }

    function signalGrid(g, x, right, high, low, divisions) {
        for (let i = 0; i <= divisions; ++i) {
            const pos = x + (right - x) * i / divisions;
            line(g, pos, high - 12, pos, low + 12);
        }
        for (const [y, name] of [[high, '1'], [low, '0']]) {
            label(g, name, x - 16, y, theme.dim, 'right', 13);
            line(g, x - 7, y, right + 7, y);
        }
    }

    // 按 timerValues 的分频顺序搜索，误差相同时保留较小的预分频值。
    function timer(clock, target) {
        let best = null;
        for (let div = 1; div <= 65536; ++div) {
            const ratio = clock / (target * div);
            const base = Math.min(65536, Math.max(1, Math.floor(ratio)));
            for (let n = base; n <= Math.min(65536, base + 1); ++n) {
                const hz = clock / (div * n), error = Math.abs(hz - target);
                if (!best || error < best.error) best = {hz, error, n};
            }
            if (!best.error || ratio < 1) break;
        }
        return best;
    }

    function pwm(g, w, [clockMHz, target, duty]) {
        const {blue, green:mint, amber:orange} = theme;
        const {hz, n} = timer(clockMHz * 1e6, target);
        const compare = Math.round(n * duty / 100), ratio = compare / n;
        heading(g, w, '边沿对齐 PWM', number(hz, 6) + ' Hz    ' + number(ratio * 100) + '%');
        const x = 48, right = w - 31, period = (right - x) / 2, high = 101, low = 173;
        signalGrid(g, x, right, high, low, 16);
        ruler(g, x, x + period, 69, '周期  ' + duration(1 / hz), blue);
        g.setLineDash([3, 4]);
        for (const pos of [x, x + period, right]) line(g, pos, 78, pos, 190, theme.dim);
        g.setLineDash([]);
        g.fillStyle = mint + '1b';
        for (let i = 0; i < 2; ++i) g.fillRect(x + i * period, high, period * ratio, low - high);
        const idle = ratio === 1 ? high : low;
        pen(g, mint, 2.5);
        g.moveTo(x - 9, idle);
        for (let i = 0; i < 2; ++i) {
            const start = x + i * period, end = start + period * ratio;
            g.lineTo(start, idle);
            if (ratio > 0) {
                g.lineTo(start, high);
                g.lineTo(end, high);
                g.lineTo(end, idle);
            }
        }
        g.lineTo(right + 9, idle);
        g.stroke();
        if (ratio > .02 && ratio < .98) {
            const edge = x + period * ratio;
            dot(g, edge, high, orange, 3.5);
            dot(g, edge + period, high, orange, 3.5);
        }
        if (compare === 65536) label(g, '需强制有效模式', right, 64, orange, 'right');
        foot(g, w, ['高电平    ' + duration(ratio / hz), mint], ['低电平    ' + duration((1 - ratio) / hz), blue]);
    }

    function uart(g, w, [clockMHz, target, samples]) {
        const {ink, dim, blue, green:mint, amber:orange} = theme;
        const divider = Math.max(1, Math.round(clockMHz * 1e6 / (samples * target)));
        const bit = divider * samples / (clockMHz * 1e6);
        const start = 49, right = w - 32, dx = (right - start) / 10, high = 92, low = 154;
        heading(g, w, 'UART 8N1 帧结构', '低位先发');
        signalGrid(g, start, right, high, low, 10);
        for (let i = 0; i < 10; ++i) {
            const x = start + i * dx, center = x + dx / 2;
            const tint = !i ? orange : i === 9 ? blue : dim;
            const title = !i ? '起始' : i === 9 ? '停止' : 'D' + (i - 1);
            if (!i || i === 9) {
                g.fillStyle = tint + '17';
                g.fillRect(x, 48, dx, 147);
            }
            label(g, title, center, 61, tint, 'center', 12, dx - 3);
            label(g, !i ? '0' : i === 9 ? '1' : '0/1', center, 182, tint === dim ? ink : tint, 'center', 13, dx - 3, true);
        }
        line(g, start - 12, high, start, high, orange, 2.4);
        line(g, start, high, start, low, orange, 2.4);
        line(g, start, low, start + dx, low, orange, 2.4);
        line(g, right - dx, high, right + 12, high, blue, 2.4);
        ruler(g, start + dx, right - dx, 133, '8 数据位    ' + duration(bit * 8), mint);
        foot(g, w, ['位时间    ' + duration(bit), mint], ['帧时间    ' + duration(bit * 10), blue]);
    }

    function adc(g, w, [bits, reference, code, voltage]) {
        const {bg, dim, blue, green:mint, amber:orange, red} = theme;
        const full = 2 ** bits - 1;
        const codeOK = code <= full, voltageOK = voltage <= reference;
        const selected = Math.round(voltage * full / reference);
        const center = voltageOK ? selected : codeOK ? code : full;
        // 以当前转换点为中心放大最多 8 个码间隔。边界在相邻码值中间，匹配四舍五入。
        const span = Math.min(8, full);
        const lo = Math.min(Math.max(0, center - Math.floor(span / 2)), full - span), hi = lo + span;
        const left = full > 999999 ? 94 : 66, right = w - 30;
        const x = n => left + (right - left) * (n - lo) / span;
        const y = n => 165 - 102 * (n - lo) / span;
        heading(g, w, span < full ? 'ADC 局部量化阶梯' : 'ADC 量化阶梯', bits + ' bit    ' + number(reference) + ' V');
        for (let n = lo; n <= hi; ++n) {
            line(g, x(n), 56, x(n), 171);
            if (n === lo || n === hi || (n - lo) % 2 === 0) {
                line(g, left, y(n), right, y(n));
                label(g, String(n), left - 10, y(n), dim, 'right', 11);
            }
        }
        line(g, left, y(lo), right, y(hi), blue + '60');
        pen(g, mint, 2.2);
        g.moveTo(left, y(lo));
        for (let n = lo; n < hi; ++n) {
            g.lineTo(x(n + .5), y(n));
            g.lineTo(x(n + .5), y(n + 1));
        }
        g.lineTo(right, y(hi));
        g.stroke();
        if (codeOK && code >= lo && code <= hi) {
            dot(g, x(code), y(code), blue, 7);
            dot(g, x(code), y(code), bg, 4.7);
        }
        if (voltageOK) {
            const px = x(voltage * full / reference), py = y(selected);
            g.setLineDash([3, 3]);
            line(g, px, py, px, 174, orange);
            line(g, left, py, px, py, orange);
            g.setLineDash([]);
            dot(g, px, py, orange, 3.8);
        }
        const volts = n => number(n * reference / full, Math.max(5, String(full).length + 1)) + ' V';
        label(g, volts(lo), left, 190, dim, 'left', 11, (right - left) / 2 - 8);
        label(g, volts(hi), right, 190, dim, 'right', 11, (right - left) / 2 - 8);
        foot(g, w, [voltageOK ? number(voltage) + ' V  →  ' + selected : '输入电压超出量程', voltageOK ? orange : red],
            [codeOK ? code + '  →  ' + volts(code) : '数字码值超出量程', codeOK ? blue : red]);
    }

    function divider(g, w, [supply, r1, r2, cap, rise, current, low]) {
        const {bg, ink, dim, blue, green:mint, amber:orange, red} = theme;
        const split = Math.floor(w * .43), x = Math.round(split * .28);
        const vout = supply * r2 / (r1 + r2);
        const minR = (supply - low) / current, maxR = rise / (.8473 * cap);
        const valid = minR > 0 && minR <= maxR;
        label(g, '空载分压', 20, 23, ink, 'left', 14, split - 30, true);
        line(g, split, 16, split, 244);
        line(g, x, 59, x, 190, dim, 1.7);
        line(g, x - 10, 59, x + 10, 59, dim, 1.7);
        label(g, number(supply) + ' V', x, 46, dim, 'center', 12, 2 * x - 6);
        for (const [i, value] of [r1, r2].entries()) {
            const y = i ? 159 : 91;
            g.fillStyle = bg;
            g.fillRect(x - 6, y - 16, 12, 32);
            g.strokeStyle = blue;
            g.lineWidth = 1.7;
            g.strokeRect(x - 6, y - 16, 12, 32);
            label(g, 'R' + (i + 1) + '   ' + number(value) + ' kΩ', x + 18, y, dim, 'left', 12, split - x - 28);
        }
        line(g, x, 125, x + 27, 125, mint, 1.8);
        dot(g, x, 125, mint, 3.5);
        dot(g, x + 27, 125, mint);
        label(g, number(vout) + ' V', x + 38, 125, mint, 'left', 14, split - x - 48, true);
        for (let i = 0; i < 3; ++i) {
            const offset = 12 - 4 * i;
            line(g, x - offset, 190 + i * 4, x + offset, 190 + i * 4, dim, 1.6);
        }
        label(g, '静态电流    ' + number(supply / (r1 + r2)) + ' mA', 20, 232, dim, 'left', 12, split - 30);

        // 右图独立展示取最大允许上拉电阻时的 RC 充电曲线，纵轴为 VDD 的百分比。
        const left = split + 52, right = w - 22;
        const xt = t => left + (right - left) * t / 2.85;
        const yv = v => 182 - 126 * v;
        label(g, '上拉边界波形', split + 20, 23, ink, 'left', 14, w - split - 36, true);
        for (const p of [0, .3, .7, 1]) {
            const y = yv(p);
            label(g, Math.round(p * 100) + '%', left - 9, y, dim, 'right', 11);
            line(g, left, y, right, y);
        }
        const a = xt(-Math.log(.7)), b = xt(-Math.log(.3));
        g.fillStyle = orange + '14';
        g.fillRect(a, yv(1), b - a, yv(0) - yv(1));
        pen(g, mint, 2.3);
        for (let i = 0; i <= 100; ++i) {
            const t = 2.85 * i / 100;
            g.lineTo(xt(t), yv(1 - Math.exp(-t)));
        }
        g.stroke();
        for (const [xx, p] of [[a, .3], [b, .7]]) {
            g.setLineDash([3, 4]);
            line(g, xx, yv(p), xx, 197, orange);
            g.setLineDash([]);
            dot(g, xx, yv(p), orange, 3.8);
        }
        line(g, a, 197, b, 197, orange);
        label(g, number(rise) + ' ns', b + 8, 196, orange, 'left', 12, right - b - 5);
        label(g, valid ? '上拉  ' + number(minR) + ' ～ ' + number(maxR) + ' kΩ' : '上拉阻值无可行区间',
            split + 20, 232, valid ? mint : red, 'left', 12, w - split - 30);
    }

    function rgb(g, w, [r, green, b]) {
        const {ink, dim, blue, red} = theme;
        const fields = [r >> 3, green >> 2, b >> 3];
        const word = fields[0] << 11 | fields[1] << 5 | fields[2];
        const original = '#' + [r, green, b].map(n => hex(n, 2)).join('');
        // 将高位复制到低位，供 8 bit 屏幕显示量化后的 RGB565 颜色。
        const expanded = '#' + fields.map((n, i) => hex(i === 1 ? (n << 2 | n >> 4) : (n << 3 | n >> 2), 2)).join('');
        const gap = 4, width = (w - 40 - gap) / 2;
        for (const [i, fill] of [original, expanded].entries()) {
            const x = 20 + (width + gap) * i;
            label(g, i ? 'RGB565' : 'RGB888', x, 24, ink, 'left', 13, width * .5, true);
            label(g, i ? '0x' + hex(word, 4) : original, x + width - 3, 24, dim, 'right', 13, width * .5);
            g.fillStyle = fill;
            g.fillRect(x, 46, width, 83);
            g.strokeStyle = theme.grid;
            g.lineWidth = 1;
            g.strokeRect(x + .5, 46.5, width - 1, 82);
        }
        const channels = [
            [5, red, 'R', '15–11'], [6, theme.green, 'G', '10–5'], [5, blue, 'B', '4–0']
        ];
        const unit = (w - 40 - gap * 2) / 16;
        let bit = 15, start = 20;
        for (const [i, [count, color, name, range]] of channels.entries()) {
            const end = start + unit * count;
            label(g, name + '  [' + range + ']', start, 156, color, 'left', 12, unit * count - 4, true);
            for (let j = 0; j < count; ++j) {
                const x = start + unit * j;
                const set = word >> bit-- & 1;
                g.fillStyle = color + (set ? '3e' : '12');
                g.fillRect(x, 174, unit - 1.5, 31);
                label(g, String(set), x + unit / 2 - .75, 189, set ? ink : dim, 'center', 14, unit - 3, true);
            }
            line(g, start, 205, end - 1.5, 205, color, 1.4);
            label(g, fields[i] + ' / ' + (2 ** count - 1), (start + end) / 2, 231, dim, 'center');
            start = end + gap;
        }
    }

    const sheets = [pwm, uart, adc, divider, rgb];
    const models = new WeakMap();
    new MutationObserver(() => {
        const next = window.chartPalette();
        if (theme === next) return;
        theme = next;
        const canvas = document.getElementById('calculatorView');
        const state = models.get(canvas);
        if (state) render(canvas, state);
    }).observe(document.documentElement, {attributes:true, attributeFilter:['data-design']});

    // 编辑中的空字段不产生虚假的时序或电压。ADC 的上限交由绘图函数提示。
    function validInput(which, v) {
        if (!Number.isInteger(which) || v.length !== [3, 3, 4, 7, 3][which] ||
            !v.every(n => Number.isFinite(n) && n >= 0)) return false;
        switch (which) {
            case 0: return v[0] > 0 && v[1] > 0 && v[2] <= 100;
            case 1: return v.every(n => n > 0);
            case 2: return Number.isInteger(v[0]) && v[0] >= 1 && v[0] <= 32 &&
                v[1] > 0 && Number.isInteger(v[2]);
            case 3: return v.slice(0, 6).every(n => n > 0);
            case 4: return v.every(n => Number.isInteger(n) && n <= 255);
            default: return false;
        }
    }

    function render(canvas, state) {
        const width = canvas.clientWidth, height = canvas.clientHeight;
        if (!width || !height) return;
        const ratio = window.devicePixelRatio || 1;
        const px = Math.round(width * ratio), py = Math.round(height * ratio);
        if (canvas.width !== px) canvas.width = px;
        if (canvas.height !== py) canvas.height = py;
        const g = canvas.getContext('2d');
        const w = Math.max(360, width);
        // 多参数页的画布更高，保留示意图比例并在面板内居中。
        const scale = Math.min(py / 260, px / w);
        g.setTransform(1, 0, 0, 1, 0, 0);
        g.fillStyle = theme.bg;
        g.fillRect(0, 0, px, py);
        g.setTransform(px / w, 0, 0, scale, 0, (py - 260 * scale) / 2);
        g.lineJoin = 'round';
        const {which, values} = state;
        if (!validInput(which, values)) {
            label(g, '请填写有效参数', w / 2, 130, theme.dim, 'center', 14);
            return;
        }
        sheets[which](g, w, values);
    }

    window.paintCalculator = (canvas, which, values) => {
        let state = models.get(canvas);
        if (!state) {
            state = {};
            state.observer = new ResizeObserver(() => render(canvas, state));
            state.observer.observe(canvas);
            models.set(canvas, state);
        }
        state.which = which;
        state.values = values.slice();
        render(canvas, state);
    };
})();
