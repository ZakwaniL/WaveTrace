// 波形视图持有独立的有限预览。单击冻结取样，拖动平移，双击回到实时窗口。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const steps = [...$('duration').options].map(option => Number(option.value));
    const clamp = (n, low, high) => Math.max(low, Math.min(n, high));
    const numeric = v => !Number.isFinite(v) ? '—' :
        (Math.abs(v) >= 1e4 || (v && Math.abs(v) < .001)) ? v.toExponential(2) : v.toFixed(3);
    function spacing(delta) {
        const power = Math.pow(10, Math.floor(Math.log10(delta)));
        return ([1, 2, 2.5, 5, 10].find(f => f * power >= delta) || 10) * power;
    }
    const clock = ts => {
        const time = new Date(ts);
        return time.toTimeString().slice(0,8) + '.' + String(time.getMilliseconds()).padStart(3,'0');
    };

    window.ScopeView = class ScopeView {
        constructor(canvas, selected) {
            this.canvas = canvas;
            this.ctx = canvas.getContext('2d');
            this.selected = selected;
            this.duration = 10000;
            this.theme = window.chartPalette();
            this.orientation = {};
            this.guides = new ScopeGuides(this);
            this.trigger = document.createElement('button');
            this.trigger.id = 'scopeTriggerStatus';
            this.trigger.hidden = true;
            this.trigger.onclick = () => $('scopeAnalysis').click();
            canvas.parentElement.append(this.trigger);
            this.reset();
            this.observe = new ResizeObserver(() => this.draw());
            this.observe.observe(canvas);
            $('lanes').onclick = () => {
                this.split = !this.split;
                $('lanes').classList.toggle('on', this.split);
                $('lanes').setAttribute('aria-pressed', String(this.split));
                this.draw();
            };
            $('duration').onchange = () => {
                this.duration = Number($('duration').value) * 1000;
                this.draw();
            };
            $('channels').onclick = () => {
                $('channelList').hidden = !$('channelList').hidden;
            };
            document.addEventListener('pointerdown', e => {
                if (!e.target.closest('#channelList, #channels')) $('channelList').hidden = true;
            });
            $('hold').onclick = () => this.freeze(!this.frozen);
            $('realtime').onclick = () => this.freeze(false);
            this.bindPointer();
        }

        configure(orientation) {
            this.orientation = orientation;
            this.menu();
            this.draw();
        }

        syncTimebase(info) {
            this.timebase = info;
            const title = info.label || '主机接收时间';
            const warning = info.skipped ? ' · 已跳过 ' + info.skipped + ' 帧，' + info.reason : '';
            $('sampleRate').title = title + warning;
            this.showRate();
        }

        showRate() {
            const info = this.timebase;
            const prefix = info?.mode === 'device' ? '设备' : info?.mode === 'fixed' ? '固定' : '';
            const data = this.frozen || this.samples;
            const n = Math.min(128, data.length);
            const elapsed = n > 1 ? data.at(-1).time - data.at(-n).time : 0;
            const rate = info?.mode === 'fixed' ? info.rate : elapsed > 0 ? 1000 * (n - 1) / elapsed : 0;
            const value = rate ? String(+rate.toPrecision(6)) + ' Hz' : '';
            $('sampleRate').textContent = [prefix, value].filter(Boolean).join(' · ') + (info?.skipped ? ' ⚠' : '');
        }

        stamp(ms) {
            return this.timebase?.label ? Number(ms.toPrecision(8)) + ' ms' : clock(ms);
        }

        // 终端继续跟随新数据，触发快照由分析页持有。
        syncTrigger(info) {
            const labels = {armed:'等待触发', capturing:'触发后采集', captured:'查看捕获', paused:'触发暂停', mark:'触发标记'};
            const label = labels[info.state];
            this.trigger.hidden = !label;
            if (!label) return;
            const mode = ['','低于阈值','高于阈值','上升沿','下降沿','双边沿'][info.mode] || '';
            const title = info.field + ' · ' + mode + ' · ' + label +
                (info.state === 'captured' ? ' #' + info.frame + ' · ' + clock(info.hostMs ?? info.time) : '') +
                (info.count ? ' · ' + info.count + ' 次快照' : '') +
                (info.limited ? ' · 捕获窗口样本不足' : '') + ' · 点击打开波形分析';
            if (this.trigger.title !== title) {
                this.trigger.title = title;
                this.trigger.textContent = info.repeat && info.count ? label + ' · ' + info.count : label;
                this.trigger.classList.toggle('captured', info.state === 'captured');
            }
        }

        unit(key) {
            const {mapping = [], mps, radians} = this.orientation;
            const index = mapping.indexOf(key);
            const name = key.toLowerCase().replace(/[_. -]/g, '');
            if ((index >= 0 && index < 3) || (index < 0 && /^(a|acc|accel|acceleration)[xyz]$/.test(name)))
                return mps ? 'm/s²' : 'g';
            if (index >= 3 || /^(g|gyro|gyroscope|w|omega)[xyz]$/.test(name))
                return radians ? 'rad/s' : '°/s';
            return /^(yaw|pitch|roll)(deg)?$/.test(name) ? '°' : '';
        }

        applyTheme() {
            this.theme = window.chartPalette();
            const {colors} = this.theme;
            let index = 0;
            for (const channel of this.channels.values()) {
                channel.color = colors[index++ % colors.length];
                channel.label.style.setProperty('--color', channel.color);
                channel.legend?.style.setProperty('--color', channel.color);
            }
            this.draw();
        }

        reset() {
            this.samples = [];
            this.channels = new Map();
            this.latest = {};
            this.frozen = null;
            this.cursor = this.pointer = this.drag = this.nearest = null;
            this.offset = 0;
            this.guides.clear();
            this.menu();
            this.showHold();
            $('plotHint').hidden = false;
            $('channelList').hidden = true;
            this.draw();
        }

        update(samples) {
            if (!samples.length) return;
            $('plotHint').hidden = true;
            let changed = false;
            for (const point of samples) {
                this.samples.push(point);
                for (const key of Object.keys(point.values)) {
                    const index = this.channels.size;
                    if (!this.channels.has(key) && index < 16) {
                        const {colors} = this.theme;
                        this.channels.set(key, {color: colors[index % colors.length], visible: index < 3});
                        changed = true;
                    }
                }
            }
            // 独立限制点数和时间跨度。录制文件仍由后端写入原始数据。
            const last = this.samples.at(-1);
            let start = Math.max(0, this.samples.length - 12000);
            while (start < this.samples.length - 1 && this.samples[start].time < last.time - 120000) start++;
            if (start) this.samples.splice(0, start);
            if (!this.frozen) this.showRate();
            if (changed) this.menu();
            if (changed || !this.frozen) this.draw();
        }

        menu() {
            const list = $('channelList'), legend = $('legend');
            list.replaceChildren();
            legend.replaceChildren();
            $('channels').disabled = !this.channels.size;
            $('lanes').disabled = this.channels.size < 2;
            this.guides.channels(this.channels);
            if (!this.channels.size) {
                const p = document.createElement('p');
                p.textContent = '解析到数值后，这里会显示通道和读数';
                legend.append(p);
            }
            for (const [key, channel] of this.channels) {
                const label = document.createElement('label');
                label.style.setProperty('--color', channel.color);
                const checkbox = document.createElement('input');
                checkbox.type = 'checkbox';
                checkbox.checked = channel.visible;
                checkbox.onchange = () => {
                    channel.visible = checkbox.checked;
                    this.menu();
                    this.draw();
                };
                label.append(key, checkbox);
                list.append(label);
                channel.label = label;
                channel.legend = null;
                channel.value = null;
                if (!channel.visible) continue;
                const button = document.createElement('button');
                channel.legend = button;
                const name = document.createElement('span');
                name.textContent = key;
                button.style.setProperty('--color', channel.color);
                const reading = document.createElement('strong');
                channel.value = document.createTextNode('—');
                reading.append(channel.value);
                const unit = document.createElement('small');
                unit.textContent = this.unit(key);
                reading.append(unit);
                button.append(name, reading);
                button.title = key + ' · 单击隐藏，可在通道菜单恢复';
                button.onclick = () => checkbox.click();
                legend.append(button);
            }
            if (this.channels.size && !legend.children.length) {
                const show = document.createElement('button');
                show.textContent = '选择显示通道';
                show.onclick = () => $('channels').click();
                legend.append(show);
            }
        }

        showHold() {
            this.showRate();
            const frozen = !!this.frozen;
            $('realtime').hidden = !frozen;
            $('hold').classList.toggle('on', frozen);
            $('hold').title = frozen ? '恢复实时波形' : '暂停波形';
            setIcon($('hold').firstElementChild, frozen ? 'play' : 'pause');
        }

        freeze(on) {
            if (!on || !this.samples.length) {
                this.frozen = this.cursor = null;
                this.offset = 0;
            } else if (!this.frozen) this.frozen = this.samples.slice();
            this.showHold();
            this.draw();
        }

        reveal(id, raw = false) {
            const matches = s => (raw ? s.batch ?? s.id : s.id) === id;
            const sample = this.frozen?.find(matches) ?? this.samples.find(matches);
            if (!sample) return false;
            if (!this.frozen?.includes(sample)) this.frozen = this.samples.slice();
            this.cursor = sample;
            this.offset = Math.max(0, this.frozen.at(-1).time - sample.time - this.duration / 2);
            this.showHold();
            this.draw();
            return true;
        }

        bindPointer() {
            const c = this.canvas;
            c.onpointerdown = e => {
                if (!this.samples.length || e.button !== 0 || this.guides.drag || !e.isPrimary) return;
                c.setPointerCapture(e.pointerId);
                this.drag = {x: e.offsetX, offset: this.offset};
                // 首次触屏轻点可能没有 pointermove，也要按本次落点计算最近采样。
                this.pointer = e.offsetX;
                this.draw();
            };
            c.onpointermove = e => {
                if (this.guides.drag || !e.isPrimary) return;
                this.pointer = e.offsetX;
                if (this.drag && Math.abs(e.offsetX - this.drag.x) > 3) {
                    if (!this.frozen) this.freeze(true);
                    this.cursor = null;
                    this.drag.moved = true;
                    this.offset = Math.max(0, this.drag.offset + (e.offsetX - this.drag.x) * this.duration /
                        Math.max(1, c.clientWidth - 80));
                }
                this.draw();
            };
            c.onpointerup = e => {
                if (!e.isPrimary) return;
                if (this.drag && !this.drag.moved && this.nearest) {
                    this.freeze(true);
                    this.cursor = this.nearest;
                    if (this.cursor) this.selected(this.cursor.id);
                }
                this.drag = null;
                this.draw();
            };
            c.onpointercancel = () => { this.drag = this.pointer = null; this.draw(); };
            c.onpointerleave = () => { this.pointer = null; this.draw(); };
            c.ondblclick = () => this.freeze(false);
            // 游标覆盖在曲线上，滚轮命中线条或手柄时仍围绕同一时间点缩放。
            c.parentElement.addEventListener('wheel', event => {
                event.preventDefault();
                if (this.guides.drag || this.drag || !event.deltaY) return;
                const index = steps.indexOf(this.duration / 1000);
                const next = steps[clamp(index + Math.sign(event.deltaY), 0, steps.length - 1)];
                if (this.frozen) {
                    // 暂停时，滚轮缩放围绕指针处的时间展开。实时模式始终贴住最新点。
                    const x = event.clientX - c.getBoundingClientRect().left;
                    const pivot = clamp((x - 58) / Math.max(1, c.clientWidth - 80), 0, 1);
                    this.offset += (1 - pivot) * (this.duration - next * 1000);
                }
                $('duration').value = next;
                $('duration').onchange();
            }, {passive: false});
        }

        draw() {
            const c = this.canvas, g = this.ctx, theme = this.theme;
            const w = c.clientWidth, h = c.clientHeight;
            if (w < 100 || h < 60) return this.guides.suspend();
            const ratio = window.devicePixelRatio || 1;
            if (c.width !== Math.round(w * ratio) || c.height !== Math.round(h * ratio)) {
                c.width = Math.round(w * ratio);
                c.height = Math.round(h * ratio);
            }
            g.setTransform(ratio, 0, 0, ratio, 0, 0);
            g.clearRect(0, 0, w, h);
            const data = this.frozen || this.samples;
            const tracks = [...this.channels].filter(([,v]) => v.visible);
            const latest = data.at(-1)?.time || 0;
            const span = this.duration;
            // 时间戳以毫秒保存，平移/滚轮产生的小数不能让端点游标被误判为越界。
            this.offset = clamp(this.offset, 0, Math.max(0, latest - (data[0]?.time || 0) - span));
            if (span >= 1000 && !this.timebase?.label) this.offset = Math.round(this.offset);
            const end = latest - this.offset;
            const rows = data.filter(s => s.time >= end - span && s.time <= end);
            const split = this.split && tracks.length > 1;
            let lo = Infinity, hi = -Infinity;
            for (const [key, track] of tracks) {
                track.min = Infinity;
                track.max = -Infinity;
                for (const sample of rows) {
                    const v = sample.values[key];
                    if (!Number.isFinite(v)) continue;
                    track.min = Math.min(track.min,v);
                    track.max = Math.max(track.max,v);
                }
                lo = Math.min(lo,track.min);
                hi = Math.max(hi,track.max);
                track.legend.title = key + ' · ' + (Number.isFinite(track.min) ?
                    '窗口范围 ' + numeric(track.min) + ' ~ ' + numeric(track.max) : '当前窗口无数据') + ' · 单击隐藏';
            }
            if (!Number.isFinite(hi - lo)) { lo = -1; hi = 1; }
            if (hi === lo) { const gap = Math.abs(hi) * .1 || 1; lo -= gap; hi += gap; }
            const gap = spacing((hi - lo) / clamp(Math.floor(h / 42), 3, 8));
            const floor = Math.floor((lo - gap * .15) / gap) * gap;
            const ceil = Math.ceil((hi + gap * .15) / gap) * gap;
            if (!(ceil > floor && Number.isFinite(ceil - floor))) return this.guides.suspend();
            const left = 58, right = w - 22, top = 19, bottom = h - 32;
            const px = t => left + (right - left) * (1 - (end - t) / span);
            const py = v => bottom - (bottom - top) * ((v - floor) / (ceil - floor));
            g.font = '12px ' + theme.mono;
            g.textBaseline = 'middle';
            g.lineWidth = 1;
            function line(x1,y1,x2,y2,color) {
                g.strokeStyle = color;
                g.beginPath(); g.moveTo(x1,y1); g.lineTo(x2,y2); g.stroke();
            }
            const divisions = (w < 620 || span === 5000) ? 5 : 10;
            for (let n = 0; n <= divisions; n++) {
                const x = Math.round(left + (right-left) * n / divisions) + .5;
                line(x,top,x,bottom,theme.grid);
                g.textAlign = n === divisions ? 'right' : 'center';
                g.fillStyle = theme.dim;
                const ms = (n-divisions) * span / divisions - this.offset;
                const tick = span < 1000 ? +ms.toFixed(3) + ' ms' : Math.round(ms / 100) / 10 + 's';
                g.fillText(tick, x, bottom + 17, Math.max(42, (right - left) / divisions - 4));
            }
            g.textAlign = 'right';
            const decimals = clamp(1 - Math.floor(Math.log10(gap)), 0, 5);
            for (let n = 0; !split && n <= Math.min(20, Math.round((ceil-floor)/gap)); n++) {
                const v = floor + n * gap, y = Math.round(py(v)) + .5;
                const zero = Math.abs(v) < gap * .01;
                if (zero) g.globalAlpha = .46;
                line(left,y,right,y,zero ? theme.dim : theme.grid);
                g.globalAlpha = 1;
                g.fillStyle = theme.dim;
                const label = gap < 1e-5 && !zero ? v.toExponential(1) : Number(v.toFixed(decimals)).toString();
                g.fillText(label.length > 7 ? v.toExponential(1) : label, left - 10, y, 46);
            }
            this.nearest = null;
            if (this.pointer !== null && this.pointer >= left && this.pointer <= right) {
                let distance = Infinity;
                for (const s of rows) {
                    const dx = Math.abs(px(s.time) - this.pointer);
                    if (dx < distance) { distance = dx; this.nearest = s; }
                }
            }
            const hit = this.nearest || this.cursor;
            if (hit && px(hit.time) >= left && px(hit.time) <= right) {
                const x = px(hit.time);
                g.setLineDash([4,4]); line(x,top,x,bottom,theme.dim); g.setLineDash([]);
                const label = clamp(x - 49, left, right - 98);
                g.fillStyle = theme.ink;
                g.beginPath();
                if (g.roundRect) g.roundRect(label, bottom+6, 98, 21, 6);
                else g.rect(label, bottom+6, 98, 21);
                g.fill();
                g.fillStyle = theme.bg; g.textAlign = 'center';
                g.fillText(this.stamp(hit.time), label+49, bottom+17, 94);
            }
            const band = (bottom - top) / Math.max(1, tracks.length);
            if (split) {
                g.textAlign = 'right';
                tracks.forEach(([key, track], i) => {
                    const y = top + i * band;
                    line(left, y, right, y, theme.grid);
                    g.fillStyle = track.color;
                    if (band > 12) g.fillText(key, left - 8, y + band / 2, 46);
                    if (band < 55 || !Number.isFinite(track.min)) return;
                    g.fillStyle = theme.dim;
                    g.fillText(numeric(track.max), left - 8, y + band * .14, 45);
                    g.fillText(numeric(track.min), left - 8, y + band * .86, 45);
                });
            }
            g.save();
            g.beginPath(); g.rect(left-4,top-5,right-left+10,bottom-top+10); g.clip();
            for (const [index, [key, track]] of tracks.entries()) {
                // 曲线和水平游标共用每个通道的实际标尺，分轨上下各留 14%。
                let low = floor, high = ceil;
                const y0 = split ? top + index * band : top;
                const y1 = split ? y0 + band : bottom;
                if (split) {
                    const pad = track.max === track.min ? Math.abs(track.min) * .1 || 1 :
                        (track.max - track.min) * .14 / .72;
                    low = track.min - pad;
                    high = track.max + pad;
                }
                track.scale = {low, high, start:y1, end:y0};
                const yFor = v => y1 - (y1 - y0) * ((v - low) / (high - low));
                g.strokeStyle = g.fillStyle = track.color;
                g.lineJoin = 'round'; g.lineWidth = 2;
                g.beginPath();
                let last = null;
                for (const s of rows) {
                    const v = s.values[key];
                    if (!Number.isFinite(v)) continue;
                    if (!last || s.time - last.time > 1000) {
                        g.moveTo(px(s.time),yFor(v));
                        // 低频数据保留独立采样点，避免相隔一秒以上时画布看似空白。
                        g.lineTo(px(s.time) + 1.5,yFor(v));
                    } else g.lineTo(px(s.time),yFor(v));
                    last = s;
                }
                g.stroke();
                const point = hit && hit.time >= end - span && hit.time <= end ? hit : last;
                const value = point?.values[key];
                if (Number.isFinite(value)) {
                    const x = px(point.time), y = yFor(value);
                    g.globalAlpha = .2;
                    g.beginPath(); g.arc(x,y,6,0,Math.PI*2); g.fill();
                    g.globalAlpha = 1;
                    g.beginPath(); g.arc(x,y,3,0,Math.PI*2); g.fill();
                }
                track.value.data = numeric(value);
            }
            g.restore();
            this.guides.render({left, right, top, bottom, split, span, offset:this.offset, latest});
        }
    };
})();
