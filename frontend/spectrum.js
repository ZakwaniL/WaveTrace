// 终端与分析页共用原生 FFT 的单边幅值。最后一个频点始终是采样率的一半。
(() => {
    'use strict';
    const clamp = (value, lo, hi) => Math.min(hi, Math.max(lo, value));
    function number(value, precision = 5) {
        if (!Number.isFinite(value)) return '—';
        if (!value) return '0';
        const n = Number(value.toPrecision(precision));
        return n >= 1e6 || n < .001 ? n.toExponential() : String(n);
    }
    function unit(frequency) {
        return frequency >= 1e6 ? [1e6,'MHz'] : frequency >= 1e4 ? [1e3,'kHz'] : [1,'Hz'];
    }
    function hz(value, precision = 6) {
        const [scale, suffix] = unit(value);
        return number(value / scale, precision) + ' ' + suffix;
    }
    function spacing(value) {
        if (value <= Number.MIN_VALUE) return Number.MIN_VALUE;
        const power = 10 ** Math.floor(Math.log10(value)) || Number.MIN_VALUE;
        return ([1, 2, 2.5, 5, 10].find(f => power * f >= value) || 10) * power;
    }
    function add(parent, tag, id = '', className = '') {
        const element = document.createElement(tag);
        if (id) element.id = id;
        if (className) element.className = className;
        parent.append(element);
        return element;
    }
    function iconButton(parent, id, title, icon) {
        const button = add(parent, 'button', id, 'icon');
        button.type = 'button';
        button.title = title;
        button.setAttribute('aria-label', title);
        setIcon(add(button,'i'), icon);
        return button;
    }
    function text(node, value) {
        if (node.textContent !== value) node.textContent = value;
    }

    window.SpectrumView = class SpectrumView {
        constructor(post) {
            const host = document.getElementById('spectrum');
            const bar = add(host, 'div', '', 'bar');
            const heading = add(bar, 'h2');
            setIcon(add(heading, 'i'), 'spectrum');
            heading.append('频谱');
            add(bar, 'div', '', 'spacer');
            const select = this.channel = add(bar, 'select', 'spectrumChannel');
            select.setAttribute('aria-label', '频谱通道');
            select.onchange = () => post('options', {spectrumChannel:select.value});
            this.guides = iconButton(bar, 'spectrumGuides', '频率参考线', 'ruler');
            this.guides.onclick = () => {
                this.showGuides = !this.showGuides;
                this.probe = null;
                this.syncGuides();
                this.draw();
            };
            this.hold = iconButton(bar, 'spectrumHold', '暂停频谱', 'pause');
            this.hold.onclick = () => post('options', {spectrumPaused:!this.paused});
            const settings = iconButton(bar, 'spectrumAnalysis', '频谱分析设置', 'tune');
            settings.dataset.page = '3';
            settings.dataset.tab = '2';

            const scene = add(host, 'div', '', 'scene spectrum-scene');
            const canvas = this.canvas = add(scene, 'canvas', 'spectrumPlot');
            this.ctx = canvas.getContext('2d');
            canvas.tabIndex = 0;
            canvas.setAttribute('aria-label', 'FFT 线性幅值频谱，移动鼠标或按左右键查看频点');
            this.hint = add(scene, 'div', 'spectrumHint');
            this.probeLabel = add(scene, 'div', 'spectrumProbe');
            this.summary = add(host, 'div', '', 'spectrum-summary');
            const metric = (id, label) => {
                const cell = add(this.summary, 'div');
                text(add(cell,'span'), label);
                return add(cell, 'strong', id);
            };
            this.peakText = metric('spectrumPeak', '峰值频率');
            this.amplitude = metric('spectrumAmplitude', '线性幅值');
            this.resolution = metric('spectrumResolution', '分辨率');
            this.ruler = add(host, 'div', '', 'spectrum-ruler');
            this.markers = ['A','B'].map(name => this.marker(scene, name));
            this.delta = add(this.ruler, 'span', 'spectrumDelta');
            this.delta.title = '两条参考线的频率差';
            this.bindProbe();
            this.reset();
            this.resize = new ResizeObserver(() => this.draw());
            this.resize.observe(canvas);
            this.theme = new MutationObserver(() => this.draw());
            this.theme.observe(document.documentElement, {attributes:true, attributeFilter:['data-design']});
        }

        reset() {
            this.probe = this.layout = null;
            this.showGuides = false;
            for (const mark of this.markers) mark.frequency = null;
            this.update({bins:[], channels:[], paused:false});
        }

        update(data) {
            // 普通工作台状态变更不重复携带频谱。
            if (!data) return;
            const {bins = [], rate, paused, channel, channels = [], hint, title} = data;
            const key = JSON.stringify(channels);
            if (key !== this.channelKey) {
                this.channelKey = key;
                this.channel.replaceChildren(...(channels.length ? channels.map(name => new Option(name,name)) :
                    [new Option('通道','')]));
            }
            if (channels.includes(channel) && this.channel.value !== channel) this.channel.value = channel;
            this.channel.title = this.channel.value || '选择频谱通道';
            this.channel.disabled = !channels.length || !!paused;
            if (this.paused !== !!paused) {
                this.paused = !!paused;
                this.hold.title = paused ? '继续频谱' : '暂停频谱';
                this.hold.setAttribute('aria-label', this.hold.title);
                this.hold.setAttribute('aria-pressed', String(this.paused));
                setIcon(this.hold.firstElementChild, paused ? 'play' : 'pause');
            }
            this.ready = Array.isArray(bins) && bins.length > 1 && Number.isFinite(rate) &&
                rate / (2 * (bins.length - 1)) > 0 &&
                bins.every(v => Number.isFinite(v) && v >= 0);
            this.hint.hidden = this.ready;
            this.hold.disabled = !this.ready && !this.paused;
            this.guides.disabled = !this.ready;
            this.canvas.tabIndex = this.ready ? 0 : -1;
            this.summary.title = this.ready ? title || '' : '';
            this.syncGuides();
            if (!this.ready) {
                this.probe = this.layout = this.bins = null;
                this.probeLabel.hidden = true;
                text(this.hint, hint || '等待频谱采样');
                for (const output of [this.peakText, this.amplitude, this.resolution]) {
                    output.removeAttribute('title');
                    text(output, '—');
                }
            } else {
                this.bins = bins;
                this.last = bins.length - 1;
                this.limit = rate / 2;
                this.step = this.limit / this.last;
                this.peak = bins.reduce((best, n, i) => n > bins[best] ? i : best, 0);
                this.peakText.title = bins[this.peak] ? hz(this.peak * this.step, 9) : '—';
                text(this.amplitude, number(bins[this.peak]));
                this.resolution.title = hz(this.step, 9);
                if (this.probe !== null) this.probe = Math.min(this.last, this.probe);
                this.markers.forEach((mark, i) => {
                    const target = mark.frequency ?? this.limit * (i ? .75 : .25);
                    mark.index = clamp(Math.round(target / this.step), 0, this.last);
                });
            }
            this.draw();
        }

        syncGuides() {
            this.guides.setAttribute('aria-pressed', String(this.showGuides));
            const hidden = !this.ready || !this.showGuides;
            this.ruler.hidden = hidden;
            for (const mark of this.markers) mark.line.hidden = hidden;
        }

        marker(scene, name) {
            const line = add(scene, 'div', 'spectrum' + name, 'spectrum-line');
            line.tabIndex = 0;
            line.title = '参考线 ' + name + ' · 左右拖动，方向键逐频点调整';
            line.setAttribute('role', 'slider');
            line.setAttribute('aria-label', '参考频率 ' + name + '（Hz）');
            line.setAttribute('aria-valuemin', '0');
            text(add(line,'span'), name);
            const label = add(this.ruler,'span');
            const mark = {name,line,label};
            const move = index => {
                mark.index = clamp(index, 0, this.last);
                mark.frequency = mark.index * this.step;
                this.positionGuides();
            };
            let offset;
            line.onpointerdown = event => {
                if (!event.isPrimary || event.button !== 0 || !this.layout) return;
                line.focus({preventScroll:true});
                line.setPointerCapture(event.pointerId);
                offset = event.clientX - this.canvas.getBoundingClientRect().left - this.layout.x(mark.index);
            };
            line.onpointermove = event => {
                if (this.layout && line.hasPointerCapture(event.pointerId))
                    move(this.indexAt(event.clientX - offset));
            };
            line.onkeydown = event => {
                if (!this.layout) return;
                const next = this.nextIndex(event, mark.index);
                if (next !== null) move(next);
            };
            return mark;
        }

        positionGuides() {
            if (!this.layout || this.ruler.hidden) return;
            const {x, top, bottom} = this.layout;
            const [a,b] = this.markers;
            // 两线重合时一上一下保留两个手柄，可以单独拖开。
            const close = Math.abs(x(a.index) - x(b.index)) < 22;
            for (const mark of this.markers) {
                const {index, line, label, name} = mark;
                const value = index * this.step;
                const caption = name + ' ' + hz(value, this.precision);
                line.style.left = x(index) + 'px';
                line.style.top = top + 'px';
                line.style.height = bottom - top + 'px';
                line.classList.toggle('lower', close && mark === b);
                line.setAttribute('aria-valuenow', String(value));
                line.setAttribute('aria-valuemax', String(this.limit));
                line.setAttribute('aria-valuetext', hz(value));
                text(label,caption);
                label.title = caption + ' · 幅值 ' + number(this.bins[index]);
                line.title = label.title + ' · 左右拖动或按方向键调整';
            }
            text(this.delta,'Δ ' + hz(Math.abs(a.index - b.index) * this.step, this.precision));
            this.delta.title = '两条参考线的频率差 ' + this.delta.textContent;
        }

        indexAt(clientX) {
            const x = clientX - this.canvas.getBoundingClientRect().left;
            return clamp(Math.round((x - this.layout.left) * this.last / this.layout.width), 0, this.last);
        }

        nextIndex(event, index) {
            const step = event.shiftKey ? 10 : 1;
            const keys = {ArrowLeft:index-step, ArrowRight:index+step, Home:0, End:this.last};
            if (!Object.hasOwn(keys,event.key)) return null;
            event.preventDefault();
            return clamp(keys[event.key], 0, this.last);
        }

        bindProbe() {
            const canvas = this.canvas;
            const probe = index => {
                if (this.probe === index) return;
                this.probe = index;
                this.draw();
            };
            canvas.onpointerdown = canvas.onpointermove = event => {
                if (this.layout) probe(this.indexAt(event.clientX));
            };
            canvas.onpointerleave = canvas.onblur = () => probe(null);
            canvas.onkeydown = event => {
                if (!this.layout) return;
                if (event.key === 'Escape' && this.probe !== null) {
                    event.preventDefault();
                    return probe(null);
                }
                const next = this.nextIndex(event, this.probe ?? this.peak);
                if (next !== null) probe(next);
            };
        }

        draw() {
            const {canvas, ctx:g} = this;
            const w = canvas.clientWidth, h = canvas.clientHeight;
            if (!w || !h) return;
            const ratio = window.devicePixelRatio || 1;
            const px = Math.round(w * ratio), py = Math.round(h * ratio);
            if (canvas.width !== px) canvas.width = px;
            if (canvas.height !== py) canvas.height = py;
            g.setTransform(ratio, 0, 0, ratio, 0, 0);
            g.clearRect(0, 0, w, h);
            if (!this.ready || w < 95 || h < 48) {
                this.layout = null;
                this.probeLabel.hidden = true;
                return;
            }
            // 小面板减少有效位数，探针与悬停提示仍可读取详细频率。
            this.precision = w < 295 ? 3 : w < 375 ? 4 : 6;
            text(this.peakText, this.bins[this.peak] ? hz(this.peak * this.step,this.precision) : '—');
            text(this.resolution, hz(this.step,this.precision));
            const dark = document.documentElement.dataset.design === 'night';
            const color = dark ? '#45e2c5' : '#1561c0';
            const ink = dark ? '#9db2ce' : '#556c87';
            g.font = (w < 340 ? '10' : '11') + 'px Consolas, monospace';
            g.textBaseline = 'middle';
            const top = this.showGuides ? 20 : 12;
            const bottom = h - 24;
            const scale = Math.min(this.bins[this.peak] * 1.12, Number.MAX_VALUE) || 1;
            const dy = spacing(scale / clamp(Math.floor((bottom-top) / 29), 2, 8));
            const ticks = [];
            for (let i = 0; i <= 8 && i * dy <= scale; ++i) ticks.push(number(i * dy, 4));
            const left = Math.max(28, ...ticks.map(label => g.measureText(label).width + 13));
            const right = w - 13, width = right - left;
            const x = i => left + width * i / this.last;
            const y = amplitude => bottom - amplitude / scale * (bottom - top);
            this.layout = {top, bottom, left, width, x};
            g.fillStyle = ink;
            g.strokeStyle = dark ? '#23354c' : '#dfe7f1';
            g.lineWidth = 1;
            g.beginPath();
            g.textAlign = 'right';
            ticks.forEach((label, i) => {
                const row = y(i * dy);
                g.fillText(label, left - 6, row);
                g.moveTo(left,row);
                g.lineTo(right,row);
            });
            const [factor,suffix] = unit(this.limit);
            const dx = spacing(this.limit / Math.max(2, Math.floor(width / 57)));
            const end = number(this.limit / factor) + ' ' + suffix;
            const labelY = bottom + 14;
            g.fillText(end, right + 4, labelY);
            const room = right - g.measureText(end).width - 6;
            g.textAlign = 'center';
            for (let i = 0; i * dx < this.limit; ++i) {
                const col = left + width * (i * dx / this.limit);
                const label = number(i * dx / factor, 4);
                if (col + g.measureText(label).width / 2 <= room) g.fillText(label, col, labelY);
                g.moveTo(col, top);
                g.lineTo(col, bottom);
            }
            g.stroke();
            const fade = g.createLinearGradient(0, top, 0, bottom);
            fade.addColorStop(0, color + '52');
            fade.addColorStop(1, color + '05');
            g.beginPath();
            g.moveTo(x(0), y(this.bins[0]));
            for (let i = 1; i <= this.last; ++i) g.lineTo(x(i), y(this.bins[i]));
            g.strokeStyle = color;
            g.lineWidth = 1.55;
            g.lineJoin = 'round';
            g.stroke();
            g.lineTo(right, bottom);
            g.lineTo(left, bottom);
            g.fillStyle = fade;
            g.fill();
            const dot = (i, fill) => {
                g.beginPath();
                g.arc(x(i), y(this.bins[i]), 3.5, 0, Math.PI * 2);
                g.fillStyle = fill;
                g.fill();
                g.strokeStyle = dark ? '#0e1828' : '#fcfdff';
                g.stroke();
            };
            if (this.bins[this.peak]) dot(this.peak, dark ? '#ffb066' : '#bf5a10');
            this.positionGuides();
            const probe = this.probeLabel;
            probe.hidden = this.probe === null;
            if (!probe.hidden) {
                const i = this.probe, col = x(i), row = y(this.bins[i]);
                g.setLineDash([3,4]);
                g.beginPath();
                g.moveTo(col,top);
                g.lineTo(col,bottom);
                g.strokeStyle = ink;
                g.lineWidth = 1;
                g.stroke();
                g.setLineDash([]);
                dot(i, color);
                text(probe, hz(i * this.step) + ' · ' + number(this.bins[i]));
                const offset = col + 9 + probe.offsetWidth < w ? col + 9 : col - probe.offsetWidth - 9;
                probe.style.left = Math.max(2,offset) + 'px';
                probe.style.top = clamp(row - 12, 3, h - 27) + 'px';
            }
        }
    };
})();
