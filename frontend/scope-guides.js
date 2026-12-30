// 在波形的 CSS 坐标系中操作游标，读数始终保存为时间和幅值，窗口尺寸不参与存储。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const clamp = (v, low, high) => Math.min(high, Math.max(low, v));
    const number = v => !Number.isFinite(v) ? '—' : String(Number(v.toPrecision(5)));
    const time = ms => Math.abs(ms) >= 1000 ? number(ms / 1000) + ' s' : number(ms) + ' ms';
    const isTime = name => name === 'A' || name === 'B';
    const keys = ['A', 'B', 'Y1', 'Y2'];
    function node(parent, tag, id, text) {
        const child = document.createElement(tag);
        if (id) child.id = id;
        if (text) child.textContent = text;
        parent.append(child);
        return child;
    }
    function readout(id, text) {
        const field = $(id);
        if (field.textContent !== text) {
            field.textContent = text;
            field.title = text;
        }
    }
    function project(value, {start, end, low, high}) {
        return start + (end - start) * clamp((value - low) / (high - low), 0, 1);
    }
    // 即使游标重叠，也让两个手柄可以分别拖走。
    function separate(a, b, gap, low, high) {
        a = clamp(a, low, high);
        b = clamp(b, low, high);
        if (Math.abs(a - b) >= gap) return [a, b];
        const middle = clamp((a + b) / 2, low + gap / 2, high - gap / 2);
        const delta = a > b ? -gap / 2 : gap / 2;
        return [middle - delta, middle + delta];
    }

    window.ScopeGuides = class ScopeGuides {
        constructor(scope) {
            this.scope = scope;
            this.toggle = $('scopeGuides');
            this.layer = node(scope.canvas.parentElement, 'div', 'scopeGuidesLayer');
            this.layer.setAttribute('aria-label', '测量游标');
            this.layer.setAttribute('role', 'group');
            this.toggle.setAttribute('aria-controls', 'scopeGuidesLayer scopeMeasure');
            this.toggle.onclick = () => {
                this.show(!this.enabled);
                scope.draw();
            };
            this.bars = {};
            this.handles = {};
            for (const key of keys) {
                const bar = this.bars[key] = node(this.layer, 'div');
                bar.dataset.line = key;
                bar.setAttribute('aria-hidden', 'true');
                const handle = this.handles[key] = node(this.layer, 'div', '', key);
                handle.dataset.guide = key;
                handle.tabIndex = 0;
                handle.setAttribute('role', 'slider');
                handle.setAttribute('aria-orientation', isTime(key) ? 'horizontal' : 'vertical');
                handle.setAttribute('aria-label', (isTime(key) ? '时间游标 ' : '幅值游标 ') + key);
                handle.onkeydown = e => this.step(key, e);
            }
            this.layer.onpointerdown = e => this.start(e);
            this.layer.onpointermove = e => this.move(e);
            this.layer.onpointerup = this.layer.onpointercancel = this.layer.onlostpointercapture = e => {
                if (e.pointerId === this.drag?.id) this.finish();
            };
            this.measure = node($('scope'), 'div', 'scopeMeasure');
            this.measure.setAttribute('role', 'group');
            this.measure.setAttribute('aria-label', '游标读数');
            const field = (label, id, title) => {
                const cell = node(this.measure, 'div');
                cell.title = title;
                node(cell, 'span', '', label);
                node(cell, 'b', id, '—');
            };
            field('Δt', 'guideDeltaTime', 'A、B 两条时间线的间隔');
            field('1/Δt', 'guideFrequency', '将时间间隔视为一个周期时的频率');
            field('ΔY', 'guideDeltaY', '两条水平线的幅值差');
            const actions = node(this.measure, 'div', 'guideActions');
            this.channel = node(actions, 'select', 'guideChannel');
            this.channel.setAttribute('aria-label', '幅值测量通道');
            this.channel.onchange = () => scope.draw();
            const reset = node(actions, 'button', 'guideReset');
            reset.className = 'icon';
            reset.title = '重置游标位置';
            reset.setAttribute('aria-label', reset.title);
            setIcon(node(reset, 'i'), 'reset');
            reset.onclick = () => {
                this.values = {};
                scope.draw();
            };
            for (const key of keys)
                field(key, 'guide' + key, isTime(key) ? '相对最新采样的时间' : '所选通道的幅值');
        }

        clear() {
            this.show(false);
            this.values = {};
            this.channel.replaceChildren();
            this.band = null;
        }

        show(enabled) {
            this.enabled = enabled;
            if (!enabled) this.suspend();
            this.toggle.classList.toggle('on', enabled);
            this.toggle.setAttribute('aria-pressed', String(enabled));
            this.toggle.title = enabled ? '隐藏测量游标' : '测量游标 · 拖动时暂停波形';
            $('scope').classList.toggle('measuring', enabled);
            $('legend').hidden = enabled;
            this.measure.hidden = !enabled;
        }

        suspend() {
            this.finish();
            this.layer.hidden = true;
            this.view = null;
        }

        channels(channels) {
            const selected = this.channel.value;
            this.channel.replaceChildren();
            for (const [key, track] of channels)
                if (track.visible) this.channel.add(new Option(key, key, false, key === selected));
            this.toggle.disabled = !this.channel.length;
            if (this.toggle.disabled && this.enabled) this.show(false);
        }

        // A、B 相对于最后一帧计时。实时窗口跟随采样，开始测量时冻结快照，平移不改变读数。
        render(view) {
            if (!this.enabled) return;
            const {left, right, top, bottom, span, offset, split} = view;
            const key = this.channel.value;
            const track = this.scope.channels.get(key);
            if (!track?.visible || !track.scale) return this.suspend();
            this.view = view;
            this.layer.hidden = false;
            const x = this.x = {start:left, end:right, low:-offset - span, high:-offset};
            const y = this.y = track.scale;
            const unit = this.scope.unit(key);
            const amplitude = v => number(v) + (unit ? ' ' + unit : '');
            const valid = Number.isFinite(track.min) && y.high > y.low && Number.isFinite(y.high - y.low);
            this.channel.title = key + ' · ' + (split ? '仅在此分轨内测量' : '使用公共纵轴');
            this.channel.style.color = track.color;
            const v = this.values;
            v.A ??= this.snapTime(-offset - span * 2 / 3);
            v.B ??= this.snapTime(-offset - span / 3);
            if (valid && (this.band?.key !== key || this.band.split !== split || v.Y1 === undefined)) {
                this.band = {key, split};
                v.Y1 = y.low + (y.high - y.low) * .7;
                v.Y2 = y.low + (y.high - y.low) * .3;
            }
            const ax = project(v.A, x), bx = project(v.B, x);
            const [a, b] = separate(ax, bx, 26, left - 10, right + 10);
            this.place('A', ax, a, time(v.A));
            this.place('B', bx, b, time(v.B));
            const dt = Math.abs(v.B - v.A);
            readout('guideDeltaTime', time(dt));
            readout('guideFrequency', dt ? number(1000 / dt) + ' Hz' : '—');
            for (const id of ['Y1', 'Y2']) this.handles[id].hidden = this.bars[id].hidden = !valid;
            if (valid) {
                const y1 = project(v.Y1, y), y2 = project(v.Y2, y);
                const [u, w] = separate(y1, y2, 22, top + 10, bottom + 23);
                this.place('Y1', y1, u, amplitude(v.Y1));
                this.place('Y2', y2, w, amplitude(v.Y2));
            } else {
                readout('guideY1', '—');
                readout('guideY2', '—');
            }
            readout('guideDeltaY', valid ? amplitude(Math.abs(v.Y1 - v.Y2)) : '—');
        }

        place(key, pixel, anchor, text) {
            const {left, right, top, bottom, latest} = this.view;
            const horizontal = isTime(key);
            const scale = horizontal ? this.x : this.y;
            const value = this.values[key];
            const bar = this.bars[key], handle = this.handles[key];
            // 缩放、平移后超出视野的测量仍保留原值，只显示边缘手柄，避免用边界冒充实测值。
            const outside = value < scale.low || value > scale.high;
            bar.hidden = outside;
            handle.classList.toggle('outside', outside);
            if (horizontal) {
                bar.style.left = pixel + 'px';
                bar.style.top = top + 'px';
                bar.style.height = (bottom - top) + 'px';
                handle.style.left = anchor + 'px';
                handle.style.top = '10px';
            } else {
                bar.style.top = pixel + 'px';
                bar.style.left = left + 'px';
                bar.style.width = (right - left) + 'px';
                handle.style.top = anchor + 'px';
                handle.style.left = right + 10 + 'px';
            }
            let detail = this.channel.value;
            if (horizontal) {
                detail = this.scope.stamp(latest + value);
            }
            handle.title = key + ' · ' + text + ' · ' + detail + (outside ? ' · 已在视野外，拖回或重置' : ' · 拖动或按方向键微调');
            handle.setAttribute('aria-valuemin', Math.min(value, scale.low));
            handle.setAttribute('aria-valuemax', Math.max(value, scale.high));
            handle.setAttribute('aria-valuenow', value);
            handle.setAttribute('aria-valuetext', text);
            readout('guide' + key, text);
        }

        start(e) {
            const key = e.target.dataset.guide || e.target.dataset.line;
            if (!key || !this.view || this.drag || this.scope.drag || !e.isPrimary || e.button !== 0) return;
            e.preventDefault();
            this.handles[key].focus({preventScroll:true});
            if (!this.scope.frozen) this.scope.freeze(true);
            if (!this.view) return;
            const axis = isTime(key) ? this.x : this.y;
            const pos = isTime(key) ? e.clientX : e.clientY;
            this.drag = {id:e.pointerId, key, pos, pixel:project(this.values[key], axis)};
            this.layer.setPointerCapture(e.pointerId);
            this.layer.style.cursor = isTime(key) ? 'ew-resize' : 'ns-resize';
            this.handles[key].classList.add('moving');
            this.bars[key].classList.add('moving');
        }

        move(e) {
            if (e.pointerId !== this.drag?.id) return;
            const {key, pos, pixel} = this.drag;
            const axis = isTime(key) ? this.x : this.y;
            const current = isTime(key) ? e.clientX : e.clientY;
            const fraction = clamp((pixel + current - pos - axis.start) / (axis.end - axis.start), 0, 1);
            this.adjust(key, axis.low + fraction * (axis.high - axis.low));
        }

        finish() {
            if (!this.drag) return;
            const {key, id} = this.drag;
            this.drag = null;
            if (this.layer.hasPointerCapture(id)) this.layer.releasePointerCapture(id);
            this.layer.style.cursor = '';
            this.handles[key].classList.remove('moving');
            this.bars[key].classList.remove('moving');
        }

        step(key, e) {
            if (this.drag || !this.view || e.altKey || e.ctrlKey || e.metaKey) return;
            const axis = isTime(key) ? this.x : this.y;
            const step = (isTime(key) ? Math.min(1, this.view.span / 1000) : (axis.high - axis.low) / 100) * (e.shiftKey ? 10 : 1);
            let value = this.values[key];
            if (e.key === 'Home') value = axis.low;
            else if (e.key === 'End') value = axis.high;
            else if (e.key === 'ArrowLeft' || e.key === 'ArrowDown') value -= step;
            else if (e.key === 'ArrowRight' || e.key === 'ArrowUp') value += step;
            else return;
            e.preventDefault();
            if (!this.scope.frozen) this.scope.freeze(true);
            if (this.view) this.adjust(key, clamp(value, axis.low, axis.high));
        }

        snapTime(value) {
            const scale = Math.max(1, 1000 / this.view.span);
            return Math.round(value * scale) / scale;
        }

        adjust(key, value) {
            this.values[key] = isTime(key) ? this.snapTime(value) : value;
            // 拖动只改游标层，无需再次遍历波形样本。
            this.render(this.view);
        }
    };
})();
