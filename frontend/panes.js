// 只调整现有面板的可见性与占用空间，保留画布、输入焦点和正在采集的数据。
(() => {
    'use strict';
    const $ = id => document.getElementById(id);
    const layouts = {
        split: ['scope','axis','terminal'], scope: ['scope','terminal'], axis: ['axis','terminal'],
        charts: ['scope','axis'], plot: ['scope'], triad: ['axis'], log: ['terminal'],
        fft: ['spectrum'], fftLog: ['spectrum','terminal'],
        scopeFft: ['scope','spectrum'], axisFft: ['axis','spectrum'],
        scopeFftLog: ['scope','spectrum','terminal'], axisFftLog: ['axis','spectrum','terminal'],
        allCharts: ['scope','axis','spectrum'], all: ['scope','axis','spectrum','terminal']
    };
    const names = {scope:'实时波形', axis:'三轴姿态', spectrum:'频谱', terminal:'收发记录', studio:'工具面板'};
    const solo = {scope:'plot',axis:'triad',spectrum:'fft',terminal:'log'};
    const clamp = (n, min, max) => Math.max(min,Math.min(n,max));

    // 宽度只属于当前图表组合。清除手动权重后，网格扣除分隔条再均分剩余空间。
    function chartWidths(root, widths = []) {
        for (let i = 0; i < 3; ++i) {
            const key = '--chart' + i;
            if (widths[i]) root.style.setProperty(key, widths[i] + 'fr');
            else root.style.removeProperty(key);
        }
        for (const [i,id] of ['splitX','splitX2'].entries()) {
            const percent = widths[i+1] ? Math.round(100 * widths[i] / (widths[i] + widths[i+1])) : 50;
            $(id).setAttribute('aria-valuenow', String(percent));
            $(id).setAttribute('aria-valuetext', percent + '%');
        }
    }

    function control(bar, action, handler) {
        const button = document.createElement('button');
        button.className = 'icon pane-button';
        button.type = 'button';
        button.dataset.paneAction = action;
        button.append(document.createElement('i'));
        button.onclick = handler;
        bar.append(button);
        if (action === 'zoom') {
            const title = bar.querySelector('h2');
            if (title) title.ondblclick = () => { if (button.offsetWidth) button.click(); };
        }
        return button;
    }

    function describe(button, name, icon, label) {
        const text = label + name;
        if (button.title === text) return;
        button.title = text;
        button.setAttribute('aria-label',text);
        setIcon(button.firstElementChild,icon);
    }

    // 分隔线与两侧面板共享网格轨道。只在释放指针时同步偏好。
    function divider(parent, id, horizontal, title, initial, limits, save) {
        const bar = document.createElement('div');
        bar.className = 'splitter';
        bar.id = id;
        bar.tabIndex = 0;
        bar.setAttribute('role','separator');
        bar.setAttribute('aria-orientation',horizontal ? 'horizontal' : 'vertical');
        bar.setAttribute('aria-label',title);
        bar.title = title + ' · 拖动调整，双击复位';
        parent.append(bar);
        const point = e => horizontal ? e.clientY : e.clientX;
        const chart = id === 'splitX' || id === 'splitX2';
        let drag, value;
        function set(v, persist = false, range = null) {
            if (!Number.isInteger(v) || v < 10 || v > 90) return;
            if (range?.widths) {
                // 拖动时只改变相邻两图的宽度。
                const widths = range.widths.slice();
                const left = id === 'splitX' ? 0 : 1;
                widths[left] = range.pixels * v / 100;
                widths[left+1] = range.pixels - widths[left];
                chartWidths(parent,widths);
                return;
            }
            value = v;
            const variable = parent === $('panels') ? id : 'splitChannel';
            parent.style.setProperty('--' + variable, v + 'fr');
            parent.style.setProperty('--' + variable + 'Rest', (100-v) + 'fr');
            bar.setAttribute('aria-valuenow',String(v));
            bar.setAttribute('aria-valuetext', v + '%');
            if (persist) save?.(v);
        }
        function bounds() {
            const [first, last, a, b] = limits();
            const key = horizontal ? 'offsetHeight' : 'offsetWidth';
            const pixels = first[key] + last[key];
            const min = Math.max(10,Math.ceil(a * 100 / pixels));
            const max = Math.min(90,Math.floor((pixels-b) * 100 / pixels));
            bar.setAttribute('aria-valuemin',String(min));
            bar.setAttribute('aria-valuemax',String(max));
            const widths = chart ? layouts[parent.dataset.layout].filter(name => name !== 'terminal')
                .map(name => $(name).offsetWidth) : null;
            return {pixels, min, max, start:first[key], widths};
        }
        bar.onpointerdown = e => {
            if (e.button !== 0 || !e.isPrimary) return;
            bar.setPointerCapture(e.pointerId);
            drag = {...bounds(), from:point(e), previous:value, id:e.pointerId};
            bar.classList.add('dragging');
        };
        bar.onpointermove = e => {
            if (drag?.id !== e.pointerId || !drag.pixels || drag.max < drag.min) return;
            const ratio = (drag.start + point(e) - drag.from) * 100 / drag.pixels;
            set(clamp(Math.round(ratio),drag.min,drag.max),false,drag);
        };
        bar.onlostpointercapture = e => {
            if (drag?.id !== e.pointerId) return;
            bar.classList.remove('dragging');
            if (!drag.widths && drag.previous !== value) save?.(value);
            drag = null;
        };
        bar.onpointercancel = () => {
            if (drag?.widths) chartWidths(parent,drag.widths);
            else if (drag) set(drag.previous);
        };
        const reset = () => chart ? chartWidths(parent) : set(initial,true);
        bar.ondblclick = reset;
        bar.onkeydown = e => {
            const step = e.shiftKey ? 10 : 2;
            const range = bounds(), {min,max,start,pixels} = range;
            const keys = horizontal ? {ArrowUp:-step,ArrowDown:step} : {ArrowLeft:-step,ArrowRight:step};
            if (e.key === 'Home' || e.key === 'Enter') reset();
            else if (keys[e.key] && min <= max)
                set(clamp(Math.round(100*start/pixels) + keys[e.key],min,max),true,range);
            else return;
            e.preventDefault();
        };
        if (!chart) set(initial);
        return v => { if (!drag) set(v); };
    }

    class Panes {
        constructor(post, changed) {
            this.root = $('panels');
            this.changed = changed;
            this.save = props => post('options',props);
            this.buttons = {};
            this.previous = null;
            for (const id of [...layouts.all,'studio']) {
                const bar = $(id).querySelector('.bar');
                const minimize = id === 'studio' ? null : control(bar,'minimize',() => this.toggle(id));
                if (minimize) describe(minimize,names[id],'minus','收起');
                const zoom = control(bar,'zoom',() => this.zoom(id));
                this.buttons[id] = {minimize,zoom};
            }
            for (const b of $('paneShelf').children) b.onclick = () => this.toggle(b.dataset.restore);
            const horizontalPair = i => {
                const charts = this.charts;
                const min = charts.length === 3 ? {scope:268,axis:256,spectrum:268} :
                    {scope:395,axis:303,spectrum:charts[0] === 'axis' ? 300 : 303};
                const a = charts[i], b = charts[i+1];
                return [$(a),$(b),min[a],min[b]];
            };
            divider(this.root,'splitX',false,'调整图表宽度',50,() => horizontalPair(0));
            divider(this.root,'splitX2',false,'调整姿态和频谱宽度',50,() => horizontalPair(1));
            chartWidths(this.root);
            this.setHeight = divider(this.root,'splitY',true,'调整图表和收发记录高度',60,
                () => [$(this.charts[0]),$('terminal'),225,148],splitY => this.save({splitY}));
            divider(this.root,'splitStudio',true,'调整工具和收发记录高度',58,() =>
                this.root.dataset.group === '1' ? [$('terminal'),$('studio'),140,210] :
                    [$('studio'),$('terminal'),210,140]);
            this.pairs = new Map();
            for (const id of ['mqtt','tcp','udp','ble']) this.communication($(id));
            this.refresh();
        }

        get view() { return this.root.dataset.screen; }
        get shown() { return layouts[this.root.dataset.layout]; }
        get charts() { return this.shown.filter(name => name !== 'terminal'); }
        has(id) { return this.shown.includes(id); }

        sync(s, old) {
            if (s.layout !== old.layout) this.set(s.layout,false);
            if (s.splitY !== old.splitY) this.setHeight(s.splitY);
        }
        set(value, persist = true, restoring = false) {
            if (!Object.hasOwn(layouts,value) || this.root.dataset.layout === value) return;
            const before = this.charts;
            this.previous = persist && this.shown.length > 1 && layouts[value].length === 1 ?
                this.root.dataset.layout : null;
            this.root.dataset.layout = value;
            const after = this.charts;
            if (!restoring && after.length > 1 && before.join() !== after.join())
                chartWidths(this.root);
            this.refresh();
            this.changed();
            if (persist) this.save({layout:value});
        }
        toggle(id) {
            const next = new Set(this.shown);
            if (!next.delete(id)) next.add(id);
            this.set(Object.keys(layouts).find(key => layouts[key].length === next.size &&
                layouts[key].every(name => next.has(name))));
        }
        zoom(id) {
            if (this.view === 'studio') {
                this.linkedFocus = this.linkedFocus ? '' : id;
                this.refresh();
            } else if (this.shown.length > 1) this.set(solo[id]);
            else if (this.previous) this.set(this.previous, true, true);
            else this.set(id === 'terminal' ? 'all' : 'log');
        }
        refresh() {
            const linked = this.view === 'studio' && this.root.classList.contains('linked');
            if (!linked || this.group !== this.root.dataset.group) this.linkedFocus = '';
            this.group = this.root.dataset.group;
            if (this.linkedFocus) this.root.dataset.focusPane = this.linkedFocus;
            else delete this.root.dataset.focusPane;
            const one = this.shown.length === 1;
            const charts = this.charts;
            this.root.dataset.charts = charts.length;
            this.root.classList.toggle('with-log',this.has('terminal'));
            for (const id of layouts.all) {
                const el = $(id);
                el.classList.toggle('pane-closed',!this.has(id));
                if (id !== 'terminal') el.style.setProperty('--slot',1 + 2 * charts.indexOf(id));
            }
            for (const [id,{minimize,zoom}] of Object.entries(this.buttons)) {
                if (minimize) minimize.hidden = one || linked;
                zoom.hidden = id === 'studio' && !linked;
                const restore = linked ? !!this.linkedFocus : one;
                if (!linked && one && id === 'terminal' && !this.previous)
                    describe(zoom,'全部图表','collapse','展开');
                else describe(zoom,restore ? '面板布局' : names[id],restore ? 'collapse' : 'expand',restore ? '还原' : '放大');
                zoom.setAttribute('aria-pressed',String(restore));
            }
            $('paneShelf').hidden = this.shown.length === layouts.all.length;
            for (const button of $('paneShelf').children) button.hidden = this.has(button.dataset.restore);
        }
        // 通信页的连接区和消息区分别放大，不重建订阅、连接或编辑器。
        communication(root) {
            const configs = root.querySelector('.mq-sidebar');
            const messages = root.querySelector('.mq-main');
            const left = configs.querySelector('.mq-heading,.ch-title');
            const right = messages.querySelector('.bar');
            const select = side => {
                if (side) root.dataset.focusPane = side;
                else delete root.dataset.focusPane;
                for (const [key,button,label] of [['setup',setup,'连接设置'],['messages',feed,'收发区']]) {
                    const restore = side === key;
                    describe(button,restore ? '面板布局' : label,restore ? 'collapse' : 'expand',restore ? '还原' : '放大');
                    button.setAttribute('aria-pressed',String(restore));
                }
            };
            const setup = control(left,'zoom',() => select(root.dataset.focusPane ? '' : 'setup'));
            const feed = control(right,'zoom',() => select(root.dataset.focusPane ? '' : 'messages'));
            const mqtt = root.id === 'mqtt';
            divider(root,'split-' + root.id,false,'调整连接设置和收发区宽度',mqtt ? 25 : 27,
                () => [configs,messages,mqtt ? 252 : 286,550]);
            select('');
            this.pairs.set(root.id,() => {
                if (!root.dataset.focusPane) return false;
                select('');
                return true;
            });
        }
        escape() {
            if (this.view === 'terminal') {
                this.set(this.previous || 'log', true, true);
                return true;
            }
            if (this.view === 'studio' && this.linkedFocus) {
                this.zoom(this.linkedFocus);
                return true;
            }
            return this.pairs.get(this.view)?.() || false;
        }
        revealLog() {
            if (this.view === 'terminal' && !this.has('terminal')) this.toggle('terminal');
            if (this.view === 'studio' && this.linkedFocus === 'studio') this.zoom('studio');
        }
        revealSearch() {
            this.revealLog();
            if ($(this.view)?.dataset.focusPane === 'setup') this.pairs.get(this.view)?.();
        }
    }
    window.Panes = Panes;
})();
