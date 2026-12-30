// HTML 仪表只缓存当前预览。冻结、精确取样、极值、触发与导出由持有原始帧的 C++ 会话处理。
(() => {
    'use strict';
    const views = new WeakMap();
    // 切换外观时读取一次样式，不在每帧收样或移动游标时查询布局。
    // 两套色板中同一通道的色相保持一致，前四种也用于逻辑分析图。
    let palette;
    window.chartPalette = () => {
        const root = document.documentElement;
        const dark = root.dataset.design === 'night', os = root.dataset.os;
        if (palette?.dark === dark && palette.os === os) return palette;
        const style = getComputedStyle(root);
        const read = name => style.getPropertyValue('--' + name).trim();
        const blue = read('mint'), green = read('success'), amber = read('amber'), red = read('red');
        const colors = dark ? [
            blue, green, amber, '#c8a1ff', red, '#56d5de', '#e9d460', '#fa8dcc',
            '#9aaaff', '#b2d876', '#ff9570', '#c6b5ee', '#ffabc1', '#73c9f1', '#a9dcbe', '#ebebf0'
        ] : [
            blue, green, amber, '#7546c9', red, '#007181', '#866000', '#ad327b',
            '#4657bd', '#507621', '#b33e18', '#8654a1', '#aa365a', '#006594', '#376c5b', '#48484a'
        ];
        palette = {dark, os, colors, blue, green, amber, red, mono:read('mono'),
            bg:read('chart-bg'), ink:read('chart-ink'), dim:read('chart-text'), grid:read('chart-line')};
        return palette;
    };
    let theme = window.chartPalette();
    new MutationObserver(() => {
        const next = window.chartPalette();
        if (theme === next) return;
        theme = next;
        // 复用原有实例及相机、选中点和缩放状态，不为已关闭的工具保留引用。
        for (const canvas of document.querySelectorAll('canvas')) {
            const view = views.get(canvas);
            if (view?.kind === 'attitude') view.applyTheme();
            else view?.draw();
        }
    }).observe(document.documentElement, {attributes:true, attributeFilter:['data-design','data-os']});
    const clamp = (x, a, b) => Math.max(a, Math.min(b, x));
    const num = (v, digits = 5) => Number.isFinite(v) ? String(+v.toPrecision(digits)) : '—';
    const clock = ms => {
        const t = new Date(ms);
        return t.toTimeString().slice(0, 8) + '.' + String(t.getMilliseconds()).padStart(3, '0');
    };
    function text(g, value, x, y, color = theme.dim, align = 'left', max = 1e4, size = 12) {
        g.font = size + 'px system-ui, sans-serif';
        g.textAlign = align;
        g.textBaseline = 'middle';
        g.fillStyle = color;
        g.fillText(value, x, y, Math.max(1, max));
    }
    function line(g, x, y, x2, y2, color = theme.grid, width = 1) {
        g.strokeStyle = color;
        g.lineWidth = width;
        g.beginPath();
        g.moveTo(x, y);
        g.lineTo(x2, y2);
        g.stroke();
    }
    function dot(g, x, y, color, radius = 3) {
        g.fillStyle = color;
        g.beginPath();
        g.arc(x, y, radius, 0, 2 * Math.PI);
        g.fill();
    }
    function path(g, points, x, y, color, marks = false) {
        if (!points.length) return;
        g.strokeStyle = color;
        g.lineWidth = 1.75;
        g.lineJoin = 'round';
        g.beginPath();
        for (let i = 0; i < points.length; i += 2)
            g.lineTo(x(points[i]), y(points[i + 1]));
        g.stroke();
        if (marks || points.length === 2)
            for (let i = 0; i < points.length; i += 2)
                dot(g, x(points[i]), y(points[i + 1]), color, 2.7);
    }
    function gridLines(g, r, xLabel, yLabel) {
        const {dim} = theme;
        const nx = clamp(Math.floor(r.w / 96), 2, 10);
        const ny = clamp(Math.floor(r.h / 52), 2, 8);
        for (let j = 0; j <= nx; ++j) {
            const x = Math.round(r.x + r.w * j / nx) + .5;
            line(g, x, r.y, x, r.y + r.h);
            text(g, xLabel(j / nx), x, r.y + r.h + 15, dim, j === nx ? 'right' : 'center', r.w / nx - 4);
        }
        for (let i = 0; i <= ny; ++i) {
            const y = Math.round(r.y + r.h * (1 - i / ny)) + .5;
            line(g, r.x, y, r.x + r.w, y);
            text(g, yLabel(i / ny), r.x - 9, y, dim, 'right', r.x - 13);
        }
    }
    const inside = (point, rect) => point && rect && point.x >= rect.x && point.x <= rect.x + rect.w &&
        point.y >= rect.y && point.y <= rect.y + rect.h;

    class Plot {
        constructor(canvas) {
            this.c = canvas;
            this.g = canvas.getContext('2d');
            this.track();
            this.observer = new ResizeObserver(() => this.draw());
            this.observer.observe(canvas);
        }
        show(data, emit) {
            this.d = data;
            this.emit = emit;
            this.draw();
        }
        track() {
            this.c.onpointermove = e => {
                this.pointer = {x: e.offsetX, y: e.offsetY};
                this.draw();
            };
            this.c.onpointerleave = () => { this.pointer = null; this.draw(); };
        }
        draw() {
            const {g, c, d} = this;
            const w = c.clientWidth, h = c.clientHeight;
            if (!d || w < 50 || h < 35) return;
            const ratio = window.devicePixelRatio || 1;
            const width = Math.round(w * ratio), height = Math.round(h * ratio);
            if (c.width !== width) c.width = width;
            if (c.height !== height) c.height = height;
            g.setTransform(ratio, 0, 0, ratio, 0, 0);
            g.clearRect(0, 0, w, h);
            g.save();
            this.paint(g, w, h, d);
            g.restore();
        }
    }

    // 悬停在前端查询压缩曲线，落点传回绝对毫秒，后端再用完整数据定位 A / B。
    function nearest(points, t) {
        let low = 0, high = points.length / 2;
        while (low < high) {
            const mid = (low + high) >> 1;
            if (points[2 * mid] < t) low = mid + 1;
            else high = mid;
        }
        const i = low * 2;
        return points[i && (i >= points.length || t - points[i - 2] <= points[i] - t) ? i - 1 : i + 1];
    }

    class ScopePlot extends Plot {
        markerAt(x, y) {
            let best = 10, selected;
            for (const m of this.markers || []) {
                const distance = Math.hypot(x - m.x, y - m.y);
                if (distance <= best) { best = distance; selected = m; }
            }
            return selected;
        }
        nextMeasurement(y) {
            const d = this.d;
            if (!this.metricBar || y < this.c.clientHeight - 28) return -1;
            const current = d.measurement.index, count = d.channels.length;
            for (let n = 1; n < count; n++) {
                const i = (current + n) % count;
                if (d.channels[i].visible) return i;
            }
            return -1;
        }
        cursorX(key) {
            const s = this.d[key], r = this.plot;
            if (!s || s.ms < this.d.end - this.d.span || s.ms > this.d.end) return NaN;
            return r.x + r.w * (s.ms - this.d.end + this.d.span) / this.d.span;
        }
        cursorAt({x, y}, tolerance = 7, shift = false) {
            const r = this.plot;
            if (y < r.y || y > r.y + r.h) return null;
            const a = Math.abs(x - this.cursorX('a')), b = Math.abs(x - this.cursorX('b'));
            if (!(a <= tolerance)) return b <= tolerance ? 'b' : null;
            if (!(b <= tolerance)) return 'a';
            // 两条线吸附到同一个采样点时，上半段拖 A、下半段拖 B。
            if (shift) return 'b';
            if (Math.abs(a - b) < 1) return y > r.y + r.h / 2 ? 'b' : 'a';
            return a < b ? 'a' : 'b';
        }
        cursorTime(x) {
            const fraction = clamp((x - this.plot.x) / this.plot.w, 0, 1);
            return this.d.end - (1 - fraction) * this.d.span;
        }
        track() {
            const c = this.c;
            c.oncontextmenu = e => e.preventDefault();
            c.onpointerdown = e => {
                if (!e.isPrimary || !this.plot || this.drag) return;
                const marker = this.markerAt(e.offsetX, e.offsetY);
                if (!e.button && marker) return this.emit({op:'inspect',frame:marker.frame});
                const index = this.legendAt(e.offsetX, e.offsetY);
                const next = this.nextMeasurement(e.offsetY);
                if (!e.button && next >= 0) return this.emit({op:'measure',index:next});
                if (index >= 0) {
                    this.emit({op: 'channel', index, isolate: e.button === 2});
                } else if (!e.button) {
                    const point = {x:e.offsetX, y:e.offsetY};
                    const key = this.cursorAt(point, e.pointerType === 'touch' ? 14 : 7, e.shiftKey);
                    if (!key && !inside(point, this.plot)) return;
                    c.setPointerCapture(e.pointerId);
                    this.drag = {id:e.pointerId, key, grab:key ? e.offsetX - this.cursorX(key) : 0,
                        x:e.offsetX, last:e.offsetX, sent:0, moved:false};
                    this.draw();
                }
            };
            c.onpointermove = e => {
                if (!e.isPrimary) return;
                this.pointer = {x: e.offsetX, y: e.offsetY};
                if (this.drag && c.hasPointerCapture(e.pointerId)) {
                    const drag = this.drag;
                    if (Math.abs(e.offsetX - drag.x) > (drag.key ? 2 : 4)) drag.moved = true;
                    if (drag.moved && drag.key) drag.ms = this.cursorTime(e.offsetX - drag.grab);
                    else if (drag.moved && performance.now() - drag.sent > 80) this.pan(e.offsetX);
                }
                this.draw();
            };
            c.onpointerup = e => {
                const drag = this.drag;
                if (!drag || drag.id !== e.pointerId || !c.hasPointerCapture(e.pointerId)) return;
                // 原生 A 游标会联动日志定位，只在松手时提交一次精确取样。
                if (drag.key && (drag.moved || Math.abs(e.offsetX - drag.x) > 2)) {
                    this.emit({op:'cursor', ms:this.cursorTime(e.offsetX - drag.grab), secondary:drag.key === 'b'});
                } else if (drag.moved) this.pan(e.offsetX);
                else if (inside({x:e.offsetX, y:e.offsetY}, this.plot)) {
                    this.emit({op:'cursor', ms:this.cursorTime(e.offsetX), secondary:e.shiftKey});
                }
                this.drag = null;
                this.draw();
            };
            c.onpointercancel = c.onlostpointercapture = e => {
                if (this.drag?.id !== e.pointerId) return;
                this.drag = this.pointer = null;
                this.draw();
            };
            c.onpointerleave = () => { this.pointer = null; this.draw(); };
            c.ondblclick = e => {
                if (inside({x:e.offsetX, y:e.offsetY}, this.plot)) this.emit({op:'reset'});
            };
            c.addEventListener('wheel', event => {
                if (!inside({x:event.offsetX, y:event.offsetY}, this.plot)) return;
                event.preventDefault();
                if (this.drag) return;
                this.anchor = (event.offsetX - this.plot.x) / this.plot.w;
                this.steps = (this.steps || 0) - Math.sign(event.deltaY);
                if (this.wheelTimer) return;
                this.wheelTimer = setTimeout(() => {
                    if (this.steps && c.isConnected)
                        this.emit({op:'zoom', anchor:this.anchor, steps:clamp(this.steps, -12, 12)});
                    this.steps = this.wheelTimer = 0;
                }, 65);
            }, {passive:false});
        }
        pan(x) {
            const fraction = (x - this.drag.last) / this.plot.w;
            if (fraction) this.emit({op:'pan', fraction});
            this.drag.last = x;
            this.drag.sent = performance.now();
        }
        legendAt(x, y) {
            if (y < 5 || x < 0 || x >= this.c.clientWidth) return -1;
            const i = Math.floor((y - 5) / 26) * this.cols + Math.floor(x / this.cell);
            return i < this.d.channels.length ? i : -1;
        }
        paint(g, w, h, d) {
            const {colors, ink, dim, amber, red, bg} = theme;
            const cols = this.cols = clamp(Math.floor(w / 144), 2, 8);
            this.cell = w / cols;
            const top = 18 + Math.ceil(d.channels.length / cols) * 26;
            const m = d.measurement;
            this.metricBar = !!d.channels[m?.index]?.visible && h - top >= 124;
            const bottom = this.metricBar ? 88 : 60;
            const r = this.plot = {x:64, y:top, w:Math.max(1, w - 82), h:Math.max(1, h - top - bottom)};
            const over = this.pointer && this.legendAt(this.pointer.x, this.pointer.y);
            const grabbed = this.drag?.key || (!this.drag && this.pointer && this.cursorAt(this.pointer));
            const hover = inside(this.pointer, r) && !this.drag && !grabbed;
            const time = hover ? d.span * (this.pointer.x - r.x) / r.w : 0;
            this.c.style.cursor = grabbed ? 'ew-resize' : this.drag ? 'grabbing' : hover ? 'crosshair' :
                over != null && over >= 0 ? 'pointer' : 'default';
            this.c.title = grabbed ? '拖动调整游标 · 重叠时上半段选 A，下半段选 B' : '';
            // 移动过程中只读前端压缩曲线，不把近似值当作后端返回的准确帧。
            const preview = Number.isFinite(this.drag?.ms);
            if (preview) {
                const ms = this.drag.ms;
                const values = d.channels.map(ch => ch.points.length ? nearest(ch.points, ms - d.end + d.span) : null);
                d = {...d, [grabbed]:{ms, values}};
            }
            let lo = Infinity, hi = -Infinity;
            d.channels.forEach((ch, i) => {
                if (ch.visible && ch.count) {
                    lo = Math.min(lo, ch.min);
                    hi = Math.max(hi, ch.max);
                }
                const x = i % cols * this.cell + 12, y = 18 + Math.floor(i / cols) * 26;
                const value = grabbed ? d[grabbed]?.values[i] : hover && ch.points.length ? nearest(ch.points, time) :
                    d.a ? d.a.values[i] : ch.last;
                const color = colors[i % colors.length];
                line(g, x, y - 6, x, y + 6, ch.visible ? color : theme.grid, 4);
                text(g, ch.label, x + 10, y, ch.visible ? ink : dim, 'left', this.cell * .45 - 14);
                text(g, num(value), x + this.cell - 24, y, ch.visible ? color : dim, 'right', this.cell * .45);
                if (i === over) this.c.title = ch.label + '   ·   ' + ch.count + ' 个采样\n最小 ' +
                    num(ch.min) + '   最大 ' + num(ch.max) + '\n平均 ' + num(ch.mean) + '   峰峰值 ' +
                    num(ch.count ? ch.max - ch.min : null) + '\n单击切换可见性，右键单独显示';
            });
            for (let i = 1; i < d.comparison.length; i += 2) {
                lo = Math.min(lo, d.comparison[i]);
                hi = Math.max(hi, d.comparison[i]);
            }
            const empty = !Number.isFinite(lo);
            if (empty) { lo = -1; hi = 1; }
            const margin = hi > lo ? (hi - lo) * .09 : Math.max(.1, Math.abs(hi) * .1);
            lo = d.manual ? d.low : lo - margin;
            hi = d.manual ? d.high : hi + margin;
            const px = t => r.x + r.w * t / d.span;
            const py = v => r.y + r.h * (1 - clamp((v - lo) / (hi - lo), -2, 3));
            const scale = ms => d.span < 1000 ? num(ms, 4) + ' ms' : num(ms / 1000, 4) + ' s';
            const stamp = ms => d.clock ? num(ms, 9) + ' ms' : clock(ms);
            gridLines(g, r, f => scale((f - 1) * d.span), f => num(lo + (hi - lo) * f, 4));
            if (empty) text(g, d.channels.length ? '当前窗口没有可见采样' : '等待遥测数据',
                r.x + r.w / 2, r.y + r.h / 2, dim, 'center');
            g.save();
            g.beginPath();
            g.rect(r.x - 2, r.y, r.w + 4, r.h + 1);
            g.clip();
            if (d.comparison.length) {
                g.setLineDash([5, 4]);
                path(g, d.comparison, px, py, ink);
                g.setLineDash([]);
                text(g, '参考   ' + d.reference, r.x + r.w - 10, r.y + 16, ink, 'right', r.w / 2);
            }
            d.channels.forEach((ch, i) => {
                if (ch.visible) path(g, ch.points, px, py, colors[i % colors.length]);
            });
            const captured = Number.isFinite(d.triggerMs);
            if (captured && d.triggerMs !== d.a?.ms && d.triggerMs >= d.end - d.span && d.triggerMs <= d.end) {
                const x = px(d.triggerMs - d.end + d.span);
                g.setLineDash([2, 4]);
                line(g, x, r.y, x, r.y + r.h, amber);
                g.setLineDash([]);
                text(g, 'T', x > w - 40 ? x - 14 : x + 6, r.y + 13, amber);
            }
            const marker = (key, color) => {
                const s = d[key];
                if (!s || s.ms < d.end - d.span || s.ms > d.end) return;
                const x = px(s.ms - d.end + d.span);
                g.setLineDash([5, 4]);
                line(g, x, r.y, x, r.y + r.h, color, grabbed === key ? 2 : 1);
                g.setLineDash([]);
                const y = key === 'a' ? r.y + 13 : r.y + r.h - 13;
                text(g, key.toUpperCase(), x > w - 40 ? x - 14 : x + 6, y, color);
                d.channels.forEach((ch, i) => {
                    if (ch.visible && Number.isFinite(s.values[i])) {
                        dot(g, x, py(s.values[i]), bg, 5);
                        dot(g, x, py(s.values[i]), colors[i % colors.length], 3.5);
                    }
                });
            };
            marker('a', ink);
            marker('b', amber);
            this.markers = [];
            for (const event of d.markers || []) {
                const x = clamp(px(event.ms - d.end + d.span), r.x + 7, r.x + r.w - 7);
                const y = r.y + (event.error ? 29 : 10);
                if (y + 7 >= r.y + r.h) continue;
                const color = event.error ? red : amber;
                this.markers.push({...event,x,y});
                dot(g, x, y, color, 7);
                text(g, event.error ? '!' : 'T', x, y, bg, 'center', 12, 11);
            }
            const event = this.pointer && !this.drag && this.markerAt(this.pointer.x, this.pointer.y);
            if (event) {
                this.c.style.cursor = 'pointer';
                this.c.title = (event.error ? '解码异常' : '触发快照') + ' #' + event.frame + ' · 点击查看关联报文';
            }
            if (hover) {
                const {x, y} = this.pointer;
                g.setLineDash([3, 4]);
                line(g, x, r.y, x, r.y + r.h, dim);
                line(g, r.x, y, r.x + r.w, y, dim);
            }
            g.restore();
            let summary = (captured ? (d.limited ? '已触发 · 样本受限' : '已触发') : d.frozen ? '已冻结' : '实时')
                + '    ·    ' + scale(d.span);
            if (d.clock) summary += '    ·    ' + d.clock;
            if (d.end) summary += '    ·    ' + stamp(hover ? d.end - d.span + time : d.end);
            for (const key of ['a', 'b']) {
                const s = d[key];
                if (s) summary += '     ' + key.toUpperCase() +
                    (preview && key === grabbed ? ' ≈ ' : ' #' + s.frame + '    ') + stamp(s.ms);
            }
            if (d.a && d.b) {
                const dt = d.b.ms - d.a.ms;
                summary += '     Δt  ' + num(dt, 7) + ' ms';
                if (dt) summary += '    1/Δt  ' + num(1000 / Math.abs(dt)) + ' Hz';
                const i = d.channels.findIndex((ch, n) => ch.visible && Number.isFinite(d.b.values[n]) &&
                    Number.isFinite(d.a.values[n]));
                if (i >= 0) summary += '     Δ' + d.channels[i].label + '  ' + num(d.b.values[i] - d.a.values[i]);
            } else if (w > 670) summary += '       单击选 A    Shift + 单击选 B    拖线测量    滚轮缩放    拖动平移    双击复位';
            text(g, summary, 14, h - (this.metricBar ? 44 : 16), dim, 'left', w - 28);
            if (this.metricBar) {
                const next = this.nextMeasurement(h);
                const nameWidth = Math.min(150, w * .19);
                line(g, 12, h - 29, w - 12, h - 29);
                text(g, m.name + (next >= 0 ? '  ›' : ''), 14, h - 14, colors[m.index % colors.length], 'left', nameWidth - 8);
                const metrics = Number.isFinite(m.frequencyHz)
                    ? '频率 ' + num(m.frequencyHz) + ' Hz     周期 ' + num(m.periodMs) +
                      ' ms     占空比 ' + num(m.dutyPercent) + ' %'
                    : m.hint;
                text(g, '峰峰值 ' + num(m.peakToPeak) + '     ' + metrics,
                    14 + nameWidth, h - 14, ink, 'left', w - nameWidth - 28);
                if (this.pointer?.y >= h - 28) {
                    this.c.style.cursor = next >= 0 ? 'pointer' : 'default';
                    this.c.title = m.name + ' · 可见区间按接收时间估算 · ' + m.hint +
                        (next >= 0 ? '\n单击切换到 ' + d.channels[next].label : '');
                }
            }
        }
    }

    class SpectrumPlot extends Plot {
        paint(g, w, h, d) {
            const {blue, amber, ink, dim} = theme;
            const n = d.bins.length - 1;
            if (n <= 0) {
                text(g, d.hint || '等待频谱数据', w / 2, h / 2, dim, 'center', w - 28);
                return;
            }
            const peak = Math.max(...d.bins), max = peak > 0 ? peak * 1.18 : 1;
            const r = {x: 64, y: 45, w:w - 88, h:h - 106};
            const x = k => r.x + r.w * k / n;
            const y = amplitude => r.y + r.h * (1 - amplitude / max);
            text(g, d.title, 16, 20, ink, 'left', w - 32, 13);
            gridLines(g, r, t => num(t * d.rate / 2), f => num(max * f, 4));
            const fade = g.createLinearGradient(0, r.y, 0, r.y + r.h);
            fade.addColorStop(0, blue + '38');
            fade.addColorStop(1, blue + '03');
            g.beginPath();
            for (let k = 0; k <= n; ++k) g.lineTo(x(k), y(d.bins[k]));
            g.strokeStyle = blue;
            g.lineWidth = 1.65;
            g.stroke();
            g.lineTo(x(n), y(0));
            g.lineTo(x(0), y(0));
            g.fillStyle = fade;
            g.fill();
            const hover = inside(this.pointer, r);
            const k = hover ? Math.round((this.pointer.x - r.x) / r.w * n) : d.bins.indexOf(peak);
            g.setLineDash([4, 5]);
            line(g, x(k), r.y, x(k), r.y + r.h, amber);
            dot(g, x(k), y(d.bins[k]), amber, 4);
            text(g, (hover ? '光标' : '主峰') + '    ' + num(k * d.rate / (2 * n)) + ' Hz    幅值 ' +
                num(d.bins[k]), w - 16, h - 16, ink, 'right', w - 30);
            if (w > 510) text(g, d.hint, 16, h - 16);
        }
    }

    class LogicPlot extends Plot {
        track() {
            super.track();
            const c=this.c, move=c.onpointermove;
            this.guides=[]; this.drag=-1;
            const set=e=>{
                const rows=this.d.rows, lo=rows[0][0], hi=rows.at(-1)[0];
                this.guides[this.drag]=lo+(hi-lo)*clamp((e.offsetX-65)/(c.clientWidth-80),0,1);
                this.draw();
            };
            c.onpointerdown=e=>{
                const rows=this.d?.rows;
                if(e.button || !rows || rows.length<2 || e.offsetX<65 || c.clientWidth<=80) return;
                const lo=rows[0][0],hi=rows.at(-1)[0];
                if(hi<=lo) return;
                const dist=t=>Math.abs(65+(c.clientWidth-80)*(t-lo)/(hi-lo)-e.offsetX);
                const near=this.guides.findIndex(t=>dist(t)<8);
                this.drag=near>=0?near:this.guides.length<2?this.guides.length:
                    Number(dist(this.guides[1])<dist(this.guides[0]));
                c.setPointerCapture(e.pointerId);
                set(e);
            };
            c.onpointermove=e=>this.drag<0?move(e):set(e);
            c.onlostpointercapture=c.onpointercancel=c.onpointerup=()=>{this.drag=-1;};
            c.ondblclick=()=>{this.guides=[];this.draw();};
        }
        paint(g, w, h, d) {
            const {blue, amber, dim, ink} = theme;
            const rows = d.rows;
            if (this.revision !== d.revision) {
                this.guides=[]; this.drag=-1; this.revision=d.revision;
            }
            if (rows.length < 2 || !d.lanes.length) {
                text(g, '等待数字采样', w / 2, h / 2, dim, 'center');
                return;
            }
            const lo = rows[0][0], hi = rows.at(-1)[0];
            const x = i => 65 + (w - 80) * (hi > lo ? (rows[i][0] - lo) / (hi - lo) : i / (rows.length - 1));
            const height = (h - 28) / d.lanes.length;
            const hover = this.pointer && this.pointer.x >= x(0) && this.pointer.x <= x(rows.length - 1);
            let pos = 0;
            if (hover) while (pos + 1 < rows.length && x(pos + 1) <= this.pointer.x) ++pos;
            d.lanes.forEach((name, lane) => {
                const c = theme.colors[lane % theme.colors.length];
                const top = 3 + height * lane;
                const y = i => top + height * (rows[i][lane + 1] ? .16 : .84);
                text(g, name, 10, top + height / 2, c);
                line(g, 65, top + height, w - 15, top + height);
                g.strokeStyle = c;
                g.lineWidth = 1.8;
                g.beginPath();
                g.moveTo(x(0), y(0));
                for (let i = 1; i < rows.length; i++) {
                    g.lineTo(x(i), y(i - 1));
                    g.lineTo(x(i), y(i));
                }
                g.stroke();
                if (hover) dot(g, this.pointer.x, y(pos), c);
            });
            text(g, num(lo), 65, h - 12);
            text(g, num(hi), w - 15, h - 12, dim, 'right');
            if (hover) {
                g.setLineDash([3, 4]);
                line(g, this.pointer.x, 4, this.pointer.x, h - 25, dim);
                if (this.guides.length < 2)
                    text(g, 't = ' + num(rows[pos][0], 8), w / 2, h - 12, ink, 'center');
            }
            g.setLineDash([]);
            this.guides.forEach((v,i)=>{
                if (v<lo || v>hi || hi<=lo) return;
                const x=65+(w-80)*(v-lo)/(hi-lo),color=i?amber:blue;
                line(g,x,0,x,h-26,color,1.25);
                text(g,i?'B':'A',x+4,10,color);
            });
            if(this.guides.length===2){
                const dt=Math.abs(this.guides[1]-this.guides[0])/(d.units||1);
                const value=dt<.001?num(dt*1e6)+' µs':dt<1?num(dt*1e3)+' ms':num(dt)+' s';
                text(g,'Δt '+value+(dt>0?'   ·   1/Δt '+num(1/dt)+' Hz':''),w/2,h-12,ink,'center',Math.max(50,w-260));
            }
        }
    }

    class TrendPlot extends Plot {
        paint(g, w, h, d) {
            const {blue, amber, dim} = theme;
            if (!d.count) {
                text(g, '等待 CAN 信号', w / 2, h / 2, dim, 'center');
                return;
            }
            let lo = Infinity, hi = -Infinity;
            for (let i = 1; i < d.points.length; i += 2) {
                lo = Math.min(lo, d.points[i]);
                hi = Math.max(hi, d.points[i]);
            }
            const x = i => 70 + (w - 86) * i / Math.max(1, d.count - 1);
            const y = v => 16 + (h - 32) * (hi === lo ? .5 : (hi - v) / (hi - lo));
            text(g, num(hi), 8, 16);
            text(g, num(lo), 8, h - 16);
            line(g, 70, 16, w - 16, 16);
            line(g, 70, h - 16, w - 16, h - 16);
            path(g, d.points, x, y, blue, d.count < 24);
            if (this.pointer && this.pointer.x >= 70 && this.pointer.x <= w - 16) {
                const at = Math.round((this.pointer.x - 70) * (d.count - 1) / (w - 86));
                const value = nearest(d.points, at);
                dot(g, this.pointer.x, y(value), amber, 4);
                text(g, num(value), 8, h / 2, amber);
            }
        }
    }

    // 这里解的是原始点阵（逐行低位在前）或 RGBA，字库的最终扫描顺序由打包器决定。
    function pixels(frame) {
        const {w, h} = frame;
        const tile = document.createElement('canvas');
        tile.width = w;
        tile.height = h;
        const g = tile.getContext('2d');
        const bytes = atob(frame.bytes);
        const image = g.createImageData(w, h);
        if (frame.mono) {
            const stride = Math.ceil(w / 8);
            for (let i = 0; i < w * h; ++i) {
                const x = i % w, y = Math.floor(i / w);
                const black = bytes.charCodeAt(y * stride + (x >> 3)) & (1 << (x & 7));
                const tone = black ? 0 : 255;
                image.data[4 * i] = image.data[4 * i + 1] = image.data[4 * i + 2] = tone;
                image.data[4 * i + 3] = 255;
            }
        } else {
            for (let i = 0; i < bytes.length; ++i) image.data[i] = bytes.charCodeAt(i);
        }
        g.putImageData(image, 0, 0);
        return {tile, revision:frame.revision};
    }

    // 每个字模独立记录本笔命中的格子。同一个位掩码既驱动预览，也提交给 C++。
    class StrokeMask {
        constructor(frame, erase) {
            this.stride = Math.ceil(frame.w / 8);
            this.bits = new Uint8Array(this.stride * frame.h);
            this.tile = document.createElement('canvas');
            this.tile.width = frame.w;
            this.tile.height = frame.h;
            this.g = this.tile.getContext('2d');
            this.g.fillStyle = erase ? '#fff' : '#000';
        }
        mark(x, y) {
            const offset = y * this.stride + (x >> 3), bit = 1 << (x & 7);
            if (this.bits[offset] & bit) return;
            this.bits[offset] |= bit;
            this.g.fillRect(x, y, 1, 1);
        }
        segment(x0, y0, x1, y1) {
            // 沿较长的轴逐格前进。快拖也不跳格，反向擦除时经过相同的格子。
            const dx = x1 - x0, dy = y1 - y0;
            const steps = Math.max(Math.abs(dx), Math.abs(dy));
            this.mark(x0, y0);
            for (let i = 1; i <= steps; ++i)
                this.mark(x0 + Math.round(i * dx / steps), y0 + Math.round(i * dy / steps));
        }
    }

    class GlyphPlot extends Plot {
        fit() {
            this.zoom = 1;
            this.pan = {x:0, y:0};
            this.pending = [];
            this.drag = null;
            this.c.style.cursor = 'crosshair';
        }
        track() {
            const c = this.c;
            this.tiles = [];
            this.preview = document.createElement('canvas');
            this.fit();
            c.oncontextmenu = e => e.preventDefault();
            c.onpointerdown = e => {
                if (!e.isPrimary || !this.scale || !this.d || e.button > 2) return;
                c.setPointerCapture(e.pointerId);
                this.drag = {id:e.pointerId, x:e.offsetX, y:e.offsetY, shift:e.shiftKey || e.button === 1,
                    erase:e.button === 2, masks:new Map()};
                if (this.drag.shift) c.style.cursor = 'grabbing';
                else this.addPoint(e);
            };
            c.onpointermove = e => {
                if (this.drag?.id !== e.pointerId || !c.hasPointerCapture(e.pointerId)) return;
                if (this.drag.shift) {
                    this.pan.x += e.offsetX - this.drag.x;
                    this.pan.y += e.offsetY - this.drag.y;
                    this.drag.x = e.offsetX;
                    this.drag.y = e.offsetY;
                    this.draw();
                } else this.addPoint(e);
            };
            c.onpointerup = e => {
                if (this.drag?.id !== e.pointerId || !c.hasPointerCapture(e.pointerId)) return;
                if (!this.drag.shift) this.addPoint(e);
                const {masks, erase} = this.drag;
                this.drag = null;
                c.style.cursor = 'crosshair';
                this.commit(masks, erase);
            };
            c.onpointercancel = c.onlostpointercapture = e => {
                if (this.drag?.id !== e.pointerId) return;
                this.drag = null;
                c.style.cursor = 'crosshair';
                this.draw();
            };
            c.addEventListener('wheel', e => {
                e.preventDefault();
                const next = clamp(this.zoom * Math.pow(1.22, -Math.sign(e.deltaY)), .1, 512);
                const x = e.offsetX - c.clientWidth / 2, y = e.offsetY - c.clientHeight / 2;
                this.pan.x = x + (this.pan.x - x) * next / this.zoom;
                this.pan.y = y + (this.pan.y - y) * next / this.zoom;
                this.zoom = next;
                if (this.drag) this.drag.last = null;
                this.draw();
            }, {passive:false});
        }
        commit(masks, erase) {
            // 单帧最大 256 × 256，每批 32 帧经 Base64 编码后仍小于 WebView 的 512 KiB 限制。
            const entries = [...masks];
            for (let i = 0; i < entries.length; i += 32) {
                const batch = entries.slice(i, i + 32);
                const seq = ++this.sequence;
                this.pending.push({seq, masks:new Map(batch)});
                this.emit({op:'stroke', fit:this.d.fit, erase, seq, continued:i > 0,
                    masks:batch.map(([index, mask]) => ({index, bits:btoa(String.fromCharCode(...mask.bits))}))});
            }
        }
        addPoint(e) {
            let x = Math.floor((e.offsetX - this.ox) / this.scale);
            const y = Math.floor((e.offsetY - this.oy) / this.scale);
            const {frames} = this.d, {masks, last, erase} = this.drag;
            let index = 0;
            while (index < frames.length && x >= frames[index].w) x -= frames[index++].w + 1;
            // 字符之间有一列留白，旋转后的半宽字符还可能有不同高度。越界后重新起笔。
            if (x < 0 || index === frames.length || y < 0 || y >= frames[index].h) {
                this.drag.last = null;
                return;
            }
            if (last?.index === index && last.x === x && last.y === y) return;
            if (!masks.has(index)) masks.set(index, new StrokeMask(frames[index], erase));
            const mask = masks.get(index);
            if (last?.index === index) mask.segment(last.x, last.y, x, y);
            else mask.mark(x, y);
            this.drag.last = {index, x, y};
            this.draw();
        }
        composite(index, tile) {
            // 先在 1:1 像素上合成后再放大。分层放大时，非整数缩放会让边缘像素叠色两次。
            const active = this.drag?.masks.get(index);
            if (!active && !this.pending.some(stroke => stroke.masks.has(index))) return tile;
            const preview = this.preview;
            if (preview.width !== tile.width) preview.width = tile.width;
            if (preview.height !== tile.height) preview.height = tile.height;
            const g = preview.getContext('2d');
            g.clearRect(0, 0, tile.width, tile.height);
            g.drawImage(tile, 0, 0);
            for (const stroke of this.pending) {
                const layer = stroke.masks.get(index);
                if (layer) g.drawImage(layer.tile, 0, 0);
            }
            if (active) g.drawImage(active.tile, 0, 0);
            return preview;
        }
        paint(g, w, h, d) {
            if (!d.frames?.length) return;
            if (this.fitId !== d.fit) {
                this.fitId = d.fit;
                this.fit();
            }
            // 保留尚未确认的笔迹，避免连续落笔时较早的回包覆盖新笔。
            this.sequence = Math.max(this.sequence || 0, d.seq);
            while (this.pending.length && this.pending[0].seq <= d.seq) this.pending.shift();
            this.tiles.length = d.frames.length;
            const s = this.scale = this.zoom * Math.min((w - 24) / d.width, (h - 24) / d.height);
            let left = this.ox = (w - d.width * s) / 2 + this.pan.x;
            const top = this.oy = (h - d.height * s) / 2 + this.pan.y;
            g.imageSmoothingEnabled = false;
            d.frames.forEach((f, i) => {
                if (left < w && left + f.w * s >= 0) {
                    if (this.tiles[i]?.revision !== f.revision) this.tiles[i] = pixels(f);
                    g.drawImage(this.composite(i, this.tiles[i].tile), left, top, f.w * s, f.h * s);
                    if (s >= 6) {
                        const c = '#88888e70';
                        for (let j = 1; j < f.w; ++j)
                            line(g, left + j * s, top, left + j * s, top + f.h * s, c);
                        for (let j = 1; j < f.h; ++j)
                            line(g, left, top + j * s, left + f.w * s, top + j * s, c);
                    }
                }
                left += (f.w + 1) * s;
            });
        }
    }

    const kinds = {scope:ScopePlot, attitude:window.AxisView, fft:SpectrumPlot,
        logic:LogicPlot, dbc:TrendPlot, glyph:GlyphPlot};
    window.paintInstrument = (canvas, data, emit) => {
        const kind = data.instrument || data.name;
        if (!Object.hasOwn(kinds, kind)) return;
        let view = views.get(canvas);
        if (!view || view.kind !== kind) {
            view?.observer.disconnect();
            // 用中性衬底区分字模白色像素和画布边界，不修改点阵或 RGBA 数据。
            canvas.style.background = kind === 'glyph' ? 'var(--edge)' : 'var(--chart-bg)';
            canvas.style.touchAction = 'none';
            view = new kinds[kind](canvas);
            view.kind = kind;
            views.set(canvas, view);
        }
        if (kind === 'attitude') view.showModel(data);
        else view.show(data, emit);
    };
})();
