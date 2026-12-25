// 每个角度盘只设置一个欧拉角目标，参考线和相机共用同一组姿态投影。
(() => {
    'use strict';
    const panels = new WeakMap();
    const axes = [
        ['roll', '横滚', 'Roll', 180],
        ['pitch', '俯仰', 'Pitch', 90],
        ['yaw', '偏航', 'Yaw', 180]
    ];
    const node = (parent, tag, name, text = '') => {
        const element = document.createElement(tag);
        element.className = name;
        if (text) element.textContent = text;
        parent.append(element);
        return element;
    };

    class AngleDial {
        constructor(parent, [key, name, label, limit], redraw) {
            this.key = key;
            this.limit = limit;
            const row = node(parent, 'div', 'angle-row');
            row.dataset.angle = key;
            const dial = this.dial = node(row, 'div', 'angle-dial');
            dial.tabIndex = 0;
            dial.setAttribute('role', 'slider');
            dial.setAttribute('aria-label', name + '参考角');
            dial.setAttribute('aria-valuemin', -limit);
            dial.setAttribute('aria-valuemax', limit);
            dial.title = name + '目标角 · 拖动圆点，方向键微调，Home 归零';
            this.measured = node(dial, 'span', 'angle-measured');
            this.measured.hidden = true;
            node(dial, 'span', 'angle-target');
            const field = node(row, 'label', 'angle-field');
            node(field, 'b', '', label);
            const input = this.input = node(field, 'input', '');
            input.type = 'number';
            input.min = -limit;
            input.max = limit;
            input.step = .1;
            input.title = name + '目标角（−' + limit + '° 至 ' + limit + '°）';
            input.setAttribute('aria-label', name + '目标角（度）');
            node(field, 'span', '', '°');
            this.delta = node(row, 'span', 'angle-delta', 'Δ —');
            this.delta.title = name + '偏差 · 实测角减去目标角';
            this.set(0);

            const change = value => {
                this.set(Number.isFinite(value) ? value : this.value);
                redraw();
            };
            input.onchange = () => change(input.valueAsNumber);
            input.onkeydown = event => {
                if (event.key === 'Escape') {
                    this.set(this.value);
                    event.preventDefault();
                    input.blur();
                } else if (event.key === 'Enter') {
                    event.preventDefault();
                    input.blur();
                }
            };
            dial.onkeydown = event => {
                const step = event.shiftKey ? .1 : 1;
                const actions = {ArrowUp:step, ArrowRight:step, ArrowDown:-step, ArrowLeft:-step,
                    PageUp:10, PageDown:-10, Home:-this.value};
                if (!Object.hasOwn(actions, event.key)) return;
                event.preventDefault();
                change(this.value + actions[event.key]);
            };
            const drag = event => {
                const bounds = dial.getBoundingClientRect();
                const x = event.clientX - bounds.left - bounds.width / 2;
                const y = event.clientY - bounds.top - bounds.height / 2;
                if (Math.hypot(x, y) < 3) return;
                const degrees = Math.atan2(x, -y) * 180 / Math.PI;
                change(event.shiftKey ? degrees : Math.round(degrees));
            };
            dial.onpointerdown = event => {
                if (!event.isPrimary || event.button !== 0) return;
                dial.focus({preventScroll:true});
                dial.setPointerCapture(event.pointerId);
                drag(event);
            };
            dial.onpointermove = event => {
                if (dial.hasPointerCapture(event.pointerId)) drag(event);
            };
            dial.ondblclick = () => change(0);
        }

        set(value) {
            this.value = Math.round(Math.min(this.limit, Math.max(-this.limit, value)) * 10) / 10;
            this.input.value = this.value;
            this.dial.setAttribute('aria-valuenow', this.value);
            this.dial.setAttribute('aria-valuetext', this.value + '°');
            this.dial.style.setProperty('--target', this.value + 'deg');
        }

        update(degrees) {
            const valid = Number.isFinite(degrees);
            this.measured.hidden = !valid;
            let text = 'Δ —';
            if (valid) {
                this.measured.style.transform = 'rotate(' + degrees + 'deg)';
                let delta = degrees - this.value;
                if (this.limit === 180 && Math.abs(delta) > 180) delta -= Math.sign(delta) * 360;
                const rounded = Math.round(delta * 10) / 10;
                text = 'Δ ' + (rounded > 0 ? '+' : '') + rounded.toFixed(1) + '°';
            }
            if (this.delta.textContent !== text) this.delta.textContent = text;
        }
    }

    window.AngleGuides = class AngleGuides {
        static attach(view) {
            const terminal = view.canvas.id === 'triad';
            const host = terminal ? view.canvas.parentElement : document.getElementById('studioLayout');
            let button = document.getElementById('axisGuides');
            if (!button || !host) return null;
            // 分析页的表单会重新生成画布，角度盘留在表单外，避免拖动时被刷新掉。
            let panel = panels.get(host);
            if (!panel) {
                if (!terminal) {
                    button = button.cloneNode(true);
                    button.id = 'analysisAngleGuides';
                    document.getElementById('linkLog').before(button);
                }
                panel = new AngleGuides(host, button);
                panels.set(host, panel);
            }
            panel.redraw = () => view.draw();
            return panel;
        }

        constructor(host, button) {
            const box = this.box = node(host, 'div', 'angle-guides');
            box.id = button.id + 'Panel';
            box.setAttribute('role', 'group');
            box.setAttribute('aria-label', '姿态目标与实测偏差');
            button.setAttribute('aria-controls', box.id);
            this.dials = axes.map(axis => new AngleDial(box, axis, () => this.redraw()));
            const toggle = visible => {
                box.hidden = !visible;
                button.classList.toggle('on', visible);
                button.setAttribute('aria-pressed', String(visible));
                button.title = visible ? '隐藏角度参考线' : '显示角度参考线';
            };
            toggle(false);
            button.onclick = () => {
                toggle(box.hidden);
                this.redraw();
            };
        }

        get visible() { return !this.box.hidden; }

        update(measured) {
            for (const dial of this.dials) dial.update(measured?.[dial.key]);
            return this.dials.map(dial => dial.value);
        }
    };
})();
